# Xfce Terminal: The Workflow Fork

The primary goal of this [Xfce Terminal](https://gitlab.xfce.org/apps/xfce4-terminal)
fork is to bring the familiar interactions of **web browsers, file managers
and graphical editors** to the terminal while keeping the speed and
flexibility of the command line.

You can interact directly with the text a command prints. Ctrl+click a file
path to open it, Ctrl+Shift+click to reveal it in your file manager, or
insert it into your next command without retyping it. Scroll smoothly
through live output, double-click to select a whole link, or drag to the
edge of the window to keep selecting as the text scrolls.

With the matching [tmux fork](https://github.com/Terrydaktal/tmux), those
gestures work across tmux history too. You can scroll a selection out of
view and back without losing the highlight or your place.

## What this fork changes

The list below compares this tree with the [upstream 1.2.0 revision](https://gitlab.xfce.org/apps/xfce4-terminal/-/tree/21f0b5f27401e8b6b6355bc04d965a46da737c14)
recorded in [FORK-BASE](FORK-BASE). It groups changes by what they do, in
order of their impact on everyday use. It describes the resulting behaviour,
not every intermediate attempt. For standard features, see the
[Xfce Terminal manual](https://docs.xfce.org/apps/xfce4-terminal/start).

| Rank | Changes | What you get |
| --- | --- | --- |
| 1 | [Scrolling and resizing](#1-scrolling-and-resizing) | Follow output without losing the line you were reading. |
| 2 | [Selection and tmux](#2-selection-and-tmux) | Select immediately, drag beyond the screen and keep the range when you scroll. |
| 3 | [Clipboard and scrollback](#3-clipboard-and-scrollback) | Copy from the right buffer, paste images and export a whole transcript. |
| 4 | [Files and links](#4-files-and-links) | Open, reveal, copy or insert paths straight from program output. |
| 5 | [Updates and recovery](#5-updates-and-recovery) | Replace a window or restart just its foreground application. |
| 6 | [Titles and build status](#6-titles-and-build-status) | See which component is stale and why. |
| 7 | [Keys and desktop behaviour](#7-keys-and-desktop-behaviour) | Route shortcuts to the right program and control focus and bells. |
| 8 | [Launching and automation](#8-launching-and-automation) | Run independently and control a particular tab without focusing it. |
| 9 | [Builds and source identity](#9-builds-and-source-identity) | Choose a renderer, identify rebuilds and export verifiable source. |
| 10 | [Regression coverage](#10-regression-coverage) | Check the renderer, input routing, updates and compatibility together. |

**What's included?** The default build uses a private copy of
[SilkVTE](https://github.com/Terrydaktal/silkvte), the library that draws the
terminal. This repository supplies its integration, settings and tests.
Features that cross a process boundary are called out below. Building this
terminal does not install a tmux configuration, change a shell's startup
rules, install Application Launcher or replace the desktop's window decoration.

[Build and run](#build-and-run) · [Project layout](#project-layout) ·
[Scripts](#scripts-and-data-flow) · [Verification](#verification)

## 1. Scrolling and resizing

- **Animate output separately from navigation.** Under **Preferences > General >
  Smooth scrolling**, switch **Animate terminal output** and **Animate mouse
  wheel and touchpad** on or off independently. Both start on with the private
  renderer. Existing Xfconf settings win over the defaults.
- **Follow a command as its results arrive.** SilkVTE reveals rows as the
  screen fills, then moves the command up with its output. It can scroll
  the changing part of a screen while a prompt, input box or footer stays
  put. It accounts for inserted or replaced rows, wrapping and full redraws
  instead of animating a second copy of the fixed controls.
- **Avoid flashing half-drawn screens.** A temporary erase in a fragmented
  repaint can leave the previous complete frame visible until the next one
  is ready. A real clear still clears. Large redraws, changes of direction
  and output arriving during an animation have separate regression cases.
- **Tune the delay without changing the scroll distance.** Acceleration and
  deceleration control how output starts and stops. The lag limit bounds
  how far continuous output can run ahead, not the size of a single repaint.
  Rapid wheel input speeds up the movement rather than queuing a full delay
  for every notch.
- **Keep fractional wheel and touchpad movement.** The renderer accounts for
  paired Wayland wheel events without counting the same notch twice. Small
  deltas accumulate. With kinetic scrolling off, touchpad input settles on a
  whole row even when the device never sends an explicit stop event.
- **Share wheel distance with local tmux.** A compatible client with
  `@xfce-wheel-integration` gets the preference in tenths of a row, matched
  by client PID and terminal device. The setting is synchronised when the
  foreground job or preference changes, not by running a command on every
  notch. Mouse-aware applications still get their original events. Remote
  tmux and the Pi Opsec guest retain their own bindings and distances.
- **Type without losing your reading position.** With scroll-on-keystroke
  enabled, ordinary typing no longer jumps to the bottom. Arrow keys and
  ordinary Enter still bring the live prompt back into view.
- **Resize smoothly on KWin.** Removing the character-cell resize increment
  hint avoids the lag it caused during edge drags. The minimum size remains
  enforced. VTE still lays out whole cells; the window itself can end
  between cell boundaries. This does not change font metrics or scale input.

| Smooth scrolling control | Default | Range |
| --- | ---: | ---: |
| Output acceleration | 50 ms | 20 to 250 ms |
| Output deceleration | 70 ms | 20 to 400 ms |
| Maximum continuous output lag | 20 rows | 1 to 32 rows |
| Wheel distance per notch | 9 rows | 0.5 to 12 rows, in tenths |
| Wheel duration | 155 ms | 50 to 600 ms |
| Touchpad settling time | 200 ms | 20 to 300 ms |

[Preferences](terminal/terminal-preferences.c) ·
[Settings UI](terminal/terminal-preferences-dialog.c) ·
[Screen](terminal/terminal-screen.c) · [Scrolling checks](tests/scroll-contracts.json)

## 2. Selection and tmux

- **Keep a drag alive while output arrives.** The private renderer compares
  the text under the current selection before and after a repaint, not
  against the last clipboard selection. Unrelated output leaves the drag
  intact. Replacing the selected text itself can still invalidate it.
- **Use the terminal's own word selection inside tmux.** In verified local
  text panes and copy mode, an ordinary drag or double-click goes straight
  to VTE even though tmux has enabled outer mouse reporting. There is no
  wait for tmux to classify the click. Double-click a hyperlink to select
  its whole displayed label, including punctuation, spaces, Unicode and
  wrapped rows, not the hidden OSC 8 destination. Elsewhere normal word
  boundaries apply.
- **Scroll without turning a finished selection into a new drag.** Before
  the local tmux viewport changes, the terminal can hand the exact range
  to a compatible pane using `select-range`. The highlight can leave the
  screen and return with the text. Partial lines, line endings and
  Ctrl-drag rectangles are kept distinct. Starting a fresh selection
  clears the previous one rather than extending it.
- **Extend a held selection through history.** Keep the button down and
  roll the wheel in either direction, or hold the pointer at the top or
  bottom edge. The opposite end stays anchored as text passes underneath.
  Reversing direction, resizing and new output do not turn the operation
  into a completed selection. Releasing finishes it without copying,
  leaving copy mode or jumping to the live prompt.
- **Stop precisely at the first or last row.** Edge scrolling continues
  with a stationary pointer, stops on release or movement back inside,
  and does not start from horizontal motion alone. At a history boundary
  the pointer's column still matters. You can select half the first line
  of a new terminal without the highlight flickering to the whole line.
- **Respect application mouse input.** The route chosen on press lasts
  through motion, multiple clicks and release. Mouse-aware programs keep
  control by default. Enable **Preferences > General > Clipboard > Prefer
  text selection when applications capture the mouse** to make ordinary
  dragging select locally and Shift-drag give control back to the program.
- **Use the right history and menu.** Shift+Page Up and Shift+Page Down can
  page through local tmux and Pi-opsec history instead of the outer VTE
  buffer. Ordinary terminals retain local scrolling. In eligible local
  tmux panes and the recognised Pi Opsec viewer, drag to select visible
  text locally without holding Shift. Right-click opens the terminal menu
  without disturbing the selection. Generic SSH and Mosh connections are not
  treated as local tmux clients.
- **Recognise restored viewers and older servers.** Routing follows the
  verified foreground job through a Fish wrapper after a restore. For
  older range-only tmux builds, held drags can use compatible selection-only
  bindings. The fallback avoids bindings that would copy or exit on release.
  These integrations do not make arbitrary remote panes locally addressable.

[Mouse handling](terminal/terminal-widget.c) · [tmux bridge](terminal/terminal-tmux.c) ·
[Selection checks](tests/tmux-selection-contracts.json)

## 3. Clipboard and scrollback

- **Copy the selection you can see.** The terminal's native selection wins.
  Otherwise Copy checks the verified local tmux pane for a history selection.
  It uses `copy-pipe-no-clear` to copy that range without clearing it, moving
  the view or sending Ctrl+C to the program. A failed or timed-out query
  does not risk interrupting the job.
- **Let applications copy their own selections.** If neither layer owns a
  selection, the shortcut can reach the foreground application. Direct Codex
  gets Ctrl+Insert for Ctrl+C, so an empty copy does not clear a draft or
  quit. With matching tmux rules, `@codex-desktop-copy` also protects a
  desktop viewer sitting in history with nothing selected. This is not a
  global ban on Ctrl+C: it can still interrupt a shell command.
- **Let Ctrl+V paste an image into an agent.** When the clipboard offers
  no text, the terminal used to consume Paste without sending anything.
  It now forwards the Ctrl+V keystroke to foreground Codex, Gemini or agy,
  including in the active local tmux pane. The agent reads the image from
  the clipboard. If text is available, the terminal still uses its normal
  paste safeguards.
- **Drop raw image data as a filename.** A drop of PNG, JPEG, GIF, WebP, BMP
  or TIFF data can create a file with the matching extension in a private
  temporary directory (mode `0700`). The terminal inserts the quoted path,
  not the bytes. It checks for files older than an hour every 15 minutes
  and removes remaining drops on normal process exit.
- **Avoid accidental middle-click paste.** A configured link gesture or a
  terminal selection can still use the middle button. Clicking blank
  content without a terminal selection no longer pastes unrelated text
  from the desktop PRIMARY selection.
- **Export without making a selection.** The Edit and right-click menus
  group the existing selection commands **Copy** and **Copy as HTML** with
  the four whole-buffer commands below. The two save actions replace
  upstream's **Save Contents** entry. The whole-buffer commands keep
  their icons even when ordinary GTK menu icons are hidden.
- **Know which history is included.** All four commands cover the visible
  screen and retained VTE history, including empty or truncated buffers.
  Copy selects the whole buffer first. Save preserves the selection,
  clipboard and scroll position. None sends input to the program, recovers
  discarded lines or reads tmux's separate history.

| New command | Result |
| --- | --- |
| **Copy All Scrollback** | Plain text on the clipboard, including Unicode. |
| **Copy All Scrollback as HTML** | Escaped markup with styling such as bold and colour. Offers HTML source to text consumers and UTF-16 `text/html` to rich-text consumers. |
| **Save All Scrollback** | A UTF-8 text file, initially named `scrollback.txt`. |
| **Save All Scrollback as HTML** | A standalone UTF-8 HTML document, initially named `scrollback.html`. |

Both save dialogs ask before overwriting, allow cancellation and report
write failures. Saving as HTML requires the private renderer.

[Clipboard handling](terminal/terminal-screen.c) · [Menu actions](terminal/terminal-window.c) ·
[Export checks](tests/scrollback-copy-contracts.json)

## 4. Files and links

- **Use paths from plain output.** Open an existing selected path even when
  the program never made it a hyperlink. Automatic recognition also covers
  absolute, home-relative and project-relative paths, spaces, parentheses
  and `file:line:column` references. Literal filenames with a suffix that
  looks like a line number or a URL fragment are distinguished from
  references. Real anchors on local links survive opening.
- **Resolve relative paths where the command ran.** Use the foreground
  job's directory, including the active pane of a verified local tmux
  client, rather than the directory where the terminal or tmux server
  started. The terminal does not infer a remote filesystem from an SSH
  or Mosh title.
- **Follow a wrapped name from either end.** A path can start on another
  row, wrap after a hyphen, include wide characters or run across padding.
  Hovering the continuation first works too. VTE already handles normal
  soft wraps. If an application draws two separate rows and splits a name
  mid-word, Terminal joins them only when the first part reaches the right
  edge, the second starts at the left edge and the combined path exists.
  Directory listings stay separate: a trailing slash won't pull in the
  next row's permissions, file size or tree branches, even with file URIs
  and OSC 8 labels.
  Decimal numbers, permission columns and code fragments are filtered out.
- **Choose which programs get automatic paths.** Detection is on by default.
  The semicolon-separated application list defaults to `*`. Exclusions
  take priority and initially contain
  `nano;vi;vim;view;rvim;rview;nvim;emacs;emacsclient`. Action-time
  checks recognise foreground wrappers without treating a background job,
  a command argument or a different pane as the current editor. This avoids
  doing process and filesystem checks on every pointer movement.
- **Open a document, not an executable.** Ordinary files use their desktop
  associations. Executables, non-editable targets and files without a
  suitable handler can be revealed instead of run. JSON is treated as a
  document. Folder selection queries survive dispatch to the file manager.
- **Find a missing local target.** The optional
  [Unearth](https://github.com/Terrydaktal/unearth) fallback checks under the
  working directory, using an existing watched index where available. It
  requests a two-second timeout, includes hidden and extensionless names
  and round-trips non-UTF-8 paths. Duplicate searches coalesce, newer
  requests cancel older ones, and stale results are ignored. Dotted Python
  test identifiers can lead to the module file.
- **Separate explicit hyperlinks from automatic detection.** OSC 8 links
  still work independently of the path filters. Destination tooltips are
  on by default and can be switched off without disabling the links.
- **Configure opening and insertion independently.** Set the button and
  modifiers for each action. Parent reveal gets first refusal, then Open,
  then Insert. This matters because the default insert gesture is also
  Ctrl+Shift+left-click. Choose another trigger to insert a path that would
  otherwise be revealed.

| Gesture or menu item | Action |
| --- | --- |
| Ctrl+left-click | Open a link or selected file. The default opener also honours the existing middle-click-to-open preference. |
| Ctrl+Shift+left-click a local file or directory | Open its parent with the item selected. The file manager is configurable, defaulting to `pcmanfm`; it receives the `file://...?select=...` URI intact. |
| **Copy Path** | Copy the decoded filesystem path rather than a percent-escaped URI. |
| **Copy Link** or the email copy action | Copy the URL or bare address. Link copy actions sit with other clipboard actions, separate from opening. |
| Insert gesture or optional middle-click insertion | Insert a quoted argument so that spaces and shell metacharacters stay part of the name. Optional directory prefix and suffix markers let a Fish handler decide whether to change directories. Both markers start empty. |

[Matchers](terminal/terminal-regex.h) · [Link actions](terminal/terminal-widget.c) ·
[Native and tmux link cases](tests/test-terminal-links.c)

## 5. Updates and recovery

**Update Terminal** replaces a window. **Update Codex**, **Update Pi**,
**Restart Pi**, **Update agy** and **Restart Fish** act on a program without
replacing its window. All use installed builds. None downloads source,
compiles a program or upgrades a running tmux server.

| What's running | What happens when you update the terminal |
| --- | --- |
| Local tmux | Check the client protocol and attachment options, start the current client and reattach to the exact existing server and session. The pane programs keep running. |
| Managed Pi Opsec viewer | Reattach the viewer to its existing guest pane. Replacing the viewer does not restart Pi in the VM. |
| Plain Codex | Resume the identified conversation, not whichever chat happens to be most recent. A normal exit returns to interactive Fish in the replacement tab. |
| Plain shell or another supported program | Start a new process with its working directory and supported launch state. A fresh shell does not inherit shell-local variables. |
| Unverified, busy or changed target | Refuse the unsafe operation rather than guess which process to stop. |

- **Update just the active application.** The context menu follows the
  supported foreground program, including the active tmux pane, not the
  server, a background process or another pane. Current native builds are
  greyed out. Codex activity must be verifiably safe to interrupt.
- **Restart the right Pi session.** A compatible supervisor can retain the
  exact chat and draft. Extension or launch-profile changes offer **Restart
  Pi**; an SDK change takes priority as **Update Pi**. A current Pi has a
  disabled **Update Pi**. Pi Opsec checks the build inside the guest and
  needs a cooperative guest restart channel. The terminal does not type a
  restart command into the pane.
- **Reload Fish independently.** **Restart Fish** starts a fresh shell in the
  same directory for a replaced executable or newer user configuration.
  The dedicated return shell is kept available through a window handover.
- **Only offer a usable replacement.** **Update Terminal** stays visible
  and changes sensitivity even with the menu open. A different usable
  executable or private renderer enables it. A click authorises the
  verified preview without a second confirmation dialog. A stale terminal
  build preview can be refreshed once, not retried indefinitely.
- **Use one restart policy.** Application Launcher's daemon identifies
  applications and decides whether and how to resume them. The terminal
  and its on-demand helper manage the tabs, pseudo-terminals (PTYs) and
  window. Missing or incompatible lifecycle support stops the operation
  before application shutdown. The helper is not a second tracking daemon.
- **Pin the exact builds.** Keep file descriptors for the old and selected
  programs during handover, including the replacement terminal, tmux
  client, supported applications and Fish return shell. Recheck launch
  paths and file identities before interrupting anything. A missing or
  retargeted build aborts the update. This avoids copying executables or
  hashing entire binaries on each update.
- **Preserve tab context.** Restore tab order, active tab and individual
  working directories. Pass a limited set of colour and locale settings,
  including the absence of overrides, rather than recording a whole
  environment. Restore raw tab titles without an extra `Terminal` suffix
  until programs set new ones. Older htop and nvtop tabs can fall back
  to a command and directory. Quotes, percent signs and Unicode stay
  literal; titles with control characters or over 16 KiB are rejected.
- **Restore the actual KWin window.** Stage a separate minimised process,
  identify the replacement by its KWin window ID and set the drawable
  client size in logical pixels before mapping. This preserves the extra
  space between the last whole cell and a manually resized edge. Check
  the frame or normal geometry within two pixels. Off-screen coordinates
  are retained only with matching monitor geometry and scale.
- **Restore window state as well as position.** Check minimisation,
  maximisation, fullscreen, virtual desktops, activities, keep-above and
  keep-below, borders, shading and taskbar, pager and switcher visibility.
  A mismatch reports what differed rather than closing the original.
- **Keep the original until verification.** Per-tab startup gates hold
  back commands during staging. Verify the selected executable, mapped
  private library, placement, tabs and application handover. Bind replies
  and permission to close to the window, PID, operation and unique helper
  owner. A changed tab set, cancelled operation or missing helper cannot
  simply close the original window.
- **Handle interrupted updates.** Cancellation before interruption restores
  the original hold policy. If an interrupted native restart fails, the
  old tab stays available with input restored, even if its child exits late.
  Confirmed operations can survive a daemon restart and their result can
  be recovered. Local recovery records contain metadata, not backup
  binaries. The updater does not force-kill a program.
- **Support older running terminals.** For builds without the hold and
  update methods, a compatible daemon can use external command-line and
  KWin controls with the same application policy. It uses tab discovery
  when available; without it there must be exactly one window and one
  controlling PTY.

**Limit:** a plain-terminal restart is not a process snapshot. Old memory,
terminal scrollback and unsaved work are not transferred automatically.
Application-specific resume support is required to recover a chat or draft.

[Update actions](terminal/terminal-update.c) · [Tab restarts](terminal/terminal-restart.c) ·
[Window handover](terminal/update/) · [Recovery checks](tests/update-in-place-contracts.json)

## 6. Titles and build status

- **Put the useful part first.** The application or project comes before
  the default `Terminal` label. The fork decorates individual components
  instead of marking the entire title stale. It recognises Fish titles
  such as `fish ~/project`, Pi's `π` and the old running image left by
  agy's `agy.<timestamp>.old` rename. It preserves the readable name,
  avoids marking incidental words in paths or prose, and can add a missing
  application label without duplicating an existing one.
- **Distinguish a stale server from a stale viewer.** Match the local tmux
  attachment by its terminal and client process, including a restored
  Fish-led job. Check the client and its server separately, even if the
  active pane's application cannot be identified. Only the leading
  `tmux` label carries this result. Older servers without `config_changed`
  still get binary checks; they cannot report an unapplied config.
- **Detect private renderer changes independently.** Compare the SilkVTE
  library actually mapped into the terminal with the one a new launch
  would load. A renderer-only rebuild can mark `Terminal` stale. The update
  verifies that the replacement mapped the expected library. Replaced
  system libraries do not trigger this marker.
- **Compare running code with the local launch target.** Retain the entry
  symlink so retargeting it is detected. Compare ELF build identities, not
  just filenames, timestamps or version strings. Replacing a file with
  the same build does not count. Rolling back to the running build clears
  the mark, and replacing the process image under the same PID invalidates
  the previous result. No candidate is executed to ask its version.
- **Avoid attributing the wrong program.** Bounded, same-user foreground
  checks can follow a wrapper to one identifiable native child. Ambiguous
  children, remote programs and unsupported interpreter-only or incomplete
  images are unknown, not automatically stale. Pi can be checked by its
  runtime and extensions instead of treating Node as Pi.
- **Keep status work out of drawing and typing.** Application Launcher's
  `Freshness1` service supplies application results asynchronously. Only
  the current owner, target and report generation count. Switching tabs
  or panes, closing the window or restarting the service invalidates old
  replies. Missing or malformed results are not replaced with a guess.
- **Inspect this exact window.** **Show Info** opens Application Launcher's
  information window directly, without opening the main launcher or
  matching by title. Inspect the process tree, launch path and build.
  **Check system libraries** separately reports loaded system files that
  changed on disk; that is restart advice, not a terminal update.

The terminal encodes marks in the title with a combining strike
(`U+0336`) or underline (`U+0332`). The matching Breeze decoration renders
them as colours. Other decorations may show the marks themselves.

| Title component | Red: build replaced | Yellow: reload or client change |
| --- | --- | --- |
| `Terminal` | Executable or private SilkVTE | None |
| `tmux` | Server, even if the client or config is stale too | Client or server-reported config change |
| `fish` | Executable | Newer user configuration |
| `π` | Pi SDK | Extensions or launch profile |
| Other recognised applications | Foreground build | No general config check |

[Application monitor](terminal/terminal-application-monitor.c) ·
[Terminal monitor](terminal/terminal-build-monitor.c) ·
[Build IDs](terminal/terminal-build-id.c) · [Freshness client](terminal/terminal-freshness-client.c)

## 7. Keys and desktop behaviour

- **Keep Ctrl+Shift+C distinct from Ctrl+C.** VTE normally encodes both as
  the same interrupt byte. For local tmux and managed Pi-opsec viewers,
  including through a restored Fish wrapper, the terminal sends the shifted
  combination as CSI-u (`ESC [ 99 ; 6 u`). Matching tmux rules can handle
  copy separately from interrupt or quit, per viewer. Direct Codex can
  still receive Ctrl+Shift+C as an interrupt. Whether an application quits
  or a viewer detaches is not decided by this terminal.
- **Delete a word with Ctrl+Backspace.** Send the same Escape and DEL pair
  as Alt+Backspace. Ordinary Backspace is unchanged. The receiving program
  still decides what counts as a word or path segment.
- **Insert a newline without submitting a prompt.** Shift, Ctrl or Alt with
  Return or keypad Enter sends Ctrl+J to recognised foreground Codex,
  Gemini and agy programs, including versioned names. Ordinary Enter and
  unrelated applications keep their usual behaviour.
- **Defer the pane decision to tmux.** For local tmux and managed Pi-opsec viewers,
  send three distinct CSI-u modified Enter sequences instead of flattening
  them into Return. The optional [tmux bindings](contrib/tmux-modified-enter.conf)
  check `pane_current_command` at keypress time, translate only matching
  agent names to Ctrl+J and forward other modified keys without recursion
  or starting a shell. Load that file from the tmux configuration to opt in.
- **Keep audible bell and window urgency independent.** Changing preferences
  no longer accumulates duplicate bell handlers. Turning off **Visual bell**
  clears outstanding bell urgency and prevents new bells setting it. Sound
  and notification behaviour need not rely on leftover urgency.
- **Keep expired launch requests out of child processes.** New children
  do not inherit `XDG_ACTIVATION_TOKEN` or `DESKTOP_STARTUP_ID` from the
  original terminal launch. This does not create new tokens for shell
  commands or change KWin's focus policy.

[Key dispatch](terminal/terminal-widget.c) · [Child environment and bells](terminal/terminal-screen.c) ·
[Key checks](tests/test-terminal-keys.c)

## 8. Launching and automation

- **Pick a process model once.** **Preferences > Advanced > Launching**
  stores the separate-process choice in Xfconf. Process reuse remains the
  default. Desktop, shell and shortcut launches check the preference
  *before* forwarding to an existing server. New independent processes
  can pick up a new binary without changing existing windows.
- **Override it for one launch.** `--disable-server` starts independently;
  `--enable-server` reuses or starts a shared launch server. The last
  explicit flag wins. Arguments belonging to the child after the execute
  option or option delimiter do not change terminal launch mode. Both
  the built-in help and the [command manual](doc/xfce4-terminal.xml)
  describe the options.
- **Keep standalone processes discoverable.** Disabling launch forwarding
  no longer disables control. Each process advertises an instance on the
  session bus under `org.xfce.Terminal5.Instance.i…`, with interface
  `org.xfce.Terminal5` at `/org/xfce/Terminal`. Window and tab UUIDs
  last for their respective lifetimes, independent of title or tab order.
- **Address an exact tab without focusing it.** A same-user controller can
  send Enter or a single literal `y` to a particular input-enabled tab.
  Sending `y` does not submit it. These two actions do not provide a
  general-purpose text injection method.
- **Restart a tab without replacing its widget.** Preparation checks the
  current child, executable, absolute working directory and arguments
  (at most 128 arguments and 65,536 bytes). It blocks conflicting updates,
  temporarily holds input and returns an owner-bound token. Commit
  rechecks the program identities. A prepared operation can be cancelled
  to restore input, but a committed replacement cannot be cancelled.

| D-Bus methods added by the fork | Purpose |
| --- | --- |
| `ListTerminals` | One dictionary per tab (`aa{sv}`): window and tab UUIDs, active flag, window and available terminal titles, working directory, child PID, foreground PID/PGID, PTY and input state. |
| `SendEnter`, `SendYes` | Target the tab UUID with one of the two fixed inputs. |
| `PrepareTabRestart`, `CommitTabRestart`, `CancelTabRestart`, `GetTabRestartStatus` | Prepare, perform, cancel or inspect a single-tab handover. |
| `GetUpdateStatus`, `UpdateInPlace`, `UpdateInPlaceWithConsent` | Inspect or request a window update, including the explicit consent path. |
| `HoldForUpdate`, `CloseForUpdate`, `FinishUpdate` | Coordinate the original window with the authorised update worker. |

[Startup](terminal/main.c) · [Options](terminal/terminal-options.c) ·
[Windows](terminal/terminal-app.c) · [D-Bus service](terminal/terminal-gdbus.c)

## 9. Builds and source identity

- **Keep SilkVTE private.** Meson can follow a local GTK3 library or build
  the checksummed [pinned source](subprojects/vte.wrap). The private
  build requires the streaming-selection repair symbol, so it cannot
  silently fall back to an incompatible system VTE. The installed loader
  path is relative to the executable. No global library is replaced and
  no renderer search path is exported to child shells.
- **Separate development from packaging.** A build-tree symlink follows
  the stable `src/libvte-2.91.so.0` name across local rebuilds, including
  uncommitted changes. Packaging dereferences it into a private library
  directory instead of installing a link into a developer's home. The
  update helper and its modules also have build-tree and installed paths.
- **Identify releases and rebuilds separately.** Instead of an upstream
  development label with a short Git suffix, the terminal reports
  `UPSTREAM-forkPORTS.REWRITES.COMMITS-BUILD`, for example
  `1.2.0-fork1.2.57-0`. Ports to a new upstream base and deliberate
  whole-history reconstructions are recorded independently. The commit
  count follows first parents after the excluded base, so 99 becomes
  100, not a new history version.
- **Count builds per exact commit.** A reservation starts at zero for
  a new full commit hash, including an amendment. Rebuilds and retries
  advance that commit's counter. Dirty edits alone do not reset it.
  Shared locking handles concurrent builds and keeps old counter records.
  The full commit, dirty provenance and ELF build ID remain separate
  diagnostic information, not decorations on the public version.
- **Build without a Git checkout.** A source snapshot carries the source
  version and commit. GitHub archives use the revision substituted into
  [ARCHIVE-COMMIT](ARCHIVE-COMMIT) via [.gitattributes](.gitattributes)
  and say `archive` for the unavailable count, for example
  `1.2.0-fork1.2.archive-0`. Missing or conflicting identity records are
  rejected instead of inventing a count.
- **Keep generated files out of the source history.** The expanded
  [.gitignore](.gitignore) covers local builds and compilation databases,
  artifacts, extracted subprojects and caches, generated provenance and
  manifests, Python caches and local coding-agent state.

[Version rules](FORK-VERSIONING.md) · [Version seed](FORK-VERSION) ·
[History ledger](FORK-HISTORY.json) · [Build options](meson_options.txt)

## 10. Regression coverage

- **Test the two sides of the renderer boundary.** The combined runner
  checks standalone SilkVTE and Xfce Terminal, then replays renderer cases
  against the actual private library loaded from the terminal build.
  Live GTK3 scrolling runs at both 1x and 2x scale. Release builds retain
  GLib assertions in test executables.
- **Exercise real input paths.** Native, current tmux and older tmux cases
  cover held and completed selections, redraws during output, edge limits,
  wrapped links, foreground wrappers, shortcuts, clipboard ownership and
  failure paths. Export cases check formatting, cancellation, write errors
  and the effects on selection, viewport and clipboard. The Xvfb clipboard
  tests do not verify transfer between native Wayland applications.
- **Test replacement and refusal.** Disposable sessions exercise build
  replacement and rollback, stale asynchronous replies, service restarts,
  launch preferences and multiple tabs. Wayland tests use software-rendered
  KWin and a private launcher daemon to check geometry, real tmux
  reattachment, exact Codex resume, return to Fish and older terminal APIs.
- **Check version history without changing this checkout.** Fixtures cover
  large commit counts, separate port and rewrite counters, amendments,
  concurrent reservations, migration of old state and Git-free archives.
  Machine-readable contracts connect the behaviours to named tests.

## Build and run

Start in the repository root. The build uses Meson 1.3.2 or newer, a C
compiler, Ninja, pkg-config, Bash, Python 3 and the GTK3/Xfce development
dependencies in [meson.build](meson.build), including JSON-GLib. The
private build also needs SilkVTE's build dependencies. Window updates
use Python's GI bindings for Gio and GLib, a session bus, the matching
Application Launcher service and KWin for placement.

1. Choose the renderer. For a local SilkVTE checkout, build its GTK3
   library first. Otherwise let Meson fetch the pinned archive.
2. Configure and compile the terminal. This generates the version header
   and builds the executable and its private renderer integration.
3. Launch independently to make sure an older running terminal process
   does not handle the request.

```sh
meson setup build -Dpatched-vte=true
meson compile -C build
./build/terminal/xfce4-terminal --version
./build/terminal/xfce4-terminal --disable-server
```

| Meson choice | Renderer used |
| --- | --- |
| `-Dsilkvte-build=auto` (default) | In a Git checkout, try `../vte/build`, then `../silkvte/build`. Without a local build or Git checkout, use the pinned source. |
| `-Dsilkvte-build=/absolute/path/to/build` | Follow the specified standalone GTK3 **build directory**, not the source directory. Requires `-Dpatched-vte=true`. |
| `-Dpatched-vte=true -Dsilkvte-build=` | Force the pinned archive even if a sibling build exists. Build the GTK3 library without the GTK4 app, bindings, documentation or subproject tests. |
| `-Dpatched-vte=false -Dsilkvte-build=` | Use system VTE. This omits the private streaming-selection repair, smooth scrolling extensions and whole-buffer HTML file export. |

To change an existing build, for example:

```sh
meson setup --reconfigure build -Dpatched-vte=true -Dsilkvte-build="$HOME/repos/vte/build"
meson compile -C build
```

Meson remembers the choice. Keep the standalone build available while
using it. After a compatible SilkVTE rebuild, open a new process or use
**Update Terminal**; no terminal rebuild is required. Set
`-Dsilkvte-build=auto` to restore discovery.

## Project layout

```text
xfce4-terminal/
├── README.md, NEWS, COPYING       Fork guide, release notes and licence
├── FORK-*, ARCHIVE-COMMIT        Version rules, history and archive identity
├── meson.build, meson_options.txt Build targets, dependencies and renderer choice
├── run-patched-xfce4-terminal.sh Local build launcher
├── terminal/                     GTK application, VTE widget, tabs and services
│   └── update/                   On-demand replacement helper and KWin script
├── lib/xfce4-terminal/           Local SilkVTE link and private installation
├── subprojects/                  Pinned renderer source definition
├── contrib/                      Optional tmux key bindings
├── scripts/                      Build identity and source export
├── tests/                        Meson tests, contracts and integration runners
│   └── fixtures/                 Test processes and simulated services
├── doc/, po/                     Command documentation and translations
├── colorschemes/, icons/         Terminal resources
└── kwin-xfce4-terminal-scale/    Disabled scaling experiment
```

## Scripts and data flow

**Normal build:** Meson calls the header generator, which reserves a build
through the version scripts. You do not need to run those scripts first.
Running a reservation by hand consumes a build number.

| Script | Input and output |
| --- | --- |
| [run-patched-xfce4-terminal.sh](run-patched-xfce4-terminal.sh) | Forward terminal arguments to `build/terminal/xfce4-terminal`. Resolve the wrapper through symlinks but retain the entry path and launch kind for later build checks. |
| [scripts/fork_version.py](scripts/fork_version.py) | `source` reads Git or archive identity and emits JSON. `reserve --output DIR` locks the counter and writes text and JSON metadata. `history` and `rebase` record explicit maintenance events. |
| [scripts/source-version.sh](scripts/source-version.sh) | Print source provenance, or the exact revision with `--commit`, without allocating a build. |
| [scripts/build-version.sh](scripts/build-version.sh) | Take an optional output directory (default: repository root), reserve a build, write source and build stamps and print the build label. |
| [scripts/generate-build-header.sh](scripts/generate-build-header.sh) | Take a header path, reserve in its directory and atomically render [xfce-revision.h.in](xfce-revision.h.in) with the full version and revision. |
| [scripts/bump-version.sh](scripts/bump-version.sh) | Record `history` or `rebase --base COMMIT --upstream VERSION` in the version seed and ledger, updating the upstream boundary for a port. This does not run a Git rebase, create a commit or push. |
| [scripts/source-snapshot.sh](scripts/source-snapshot.sh) | Take a destination directory. Copy current tracked and non-ignored untracked files, or an existing bundle's manifest. Preserve symlinks, skip deleted files and reject unsafe paths or a revision change during export. Write NUL-separated `SOURCE-FILES`, `SOURCE-SHA256SUMS` for regular files, `SOURCE-VERSION` and `SOURCE-COMMIT`. |

The default locked state is `build/build-number.versions.json`, with
`build/build-number` recording the next number. Preserve this state across
cleanups or set `BUILD_COUNTER_FILE` to choose another location. The
[versioning guide](FORK-VERSIONING.md) explains migration and the limits of
the historical counts. Use a fresh destination outside the checkout for
source snapshots. Review untracked files before distributing one.

**Window replacement:** the update action starts the helper on demand.
The following files are internal parts of one operation, not commands to
run in separate terminals.

| Component | Input and output |
| --- | --- |
| [terminal-update-helper.py](terminal/update/terminal-update-helper.py) | Accept the authorised operation, communicate with the daemon, drive staging or a per-tab gate and report the outcome. |
| [processes.py](terminal/update/processes.py) | Read bounded process metadata and tab records; validate process lifetimes and whether the same tabs are still present. |
| [core.py](terminal/update/core.py) | Turn the approved plan into gated launch arguments, restore titles and environment, verify files and layout, then release or abandon the replacement. |
| [kwin.js](terminal/update/kwin.js) | Inspect the original and staged KWin windows, apply the requested placement and return the actual window ID and geometry for verification. |

**Disabled experiment:** [kwin-xfce4-terminal-scale](kwin-xfce4-terminal-scale/)
retains the effect, settings and metadata for reference. Visual scaling
left KWin hit testing and window geometry unscaled, misdirecting clicks
and breaking minimisation. [set-scale.sh](kwin-xfce4-terminal-scale/set-scale.sh)
warns, disables the effect, attempts to unload it and reconfigure KWin,
then exits unsuccessfully. It is not part of the build or update pipeline.

## Verification

For the configured terminal build, run:

```sh
meson test -C build --print-errorlogs
```

For the combined run, configure a separate GTK3 SilkVTE build with its
tests enabled and a private terminal build. Provide Xvfb, xdotool, D-Bus,
KWin Wayland, Fish, Application Launcher and the current tmux fork on
`PATH`. Point `TEST_TMUX_LEGACY` to a **different**, older tmux executable.
With sibling checkouts:

```sh
TEST_TMUX_LEGACY=/path/to/older/tmux python3 tests/verify-scrolling.py ../vte/build build
```

[verify-scrolling.py](tests/verify-scrolling.py) takes the SilkVTE build
first and the terminal build second. It compiles both, runs both Meson
suites on separate displays and buses with temporary home and XDG
directories, then checks the private library and replays the renderer
tests. Missing required cases, skipped protocol checks and a wrong library
fail the run. Each build writes `meson-logs/testlog.json`; final replay
results go to the terminal.

<details>
<summary>Source and test index by area</summary>

The sections above link to the implementations. These are the associated
interfaces, build targets, fixtures and regression suites. Meson supplies
the test inputs; the Python test drivers report pass or failure rather
than installing a build.

| Area | Files |
| --- | --- |
| Application and process interfaces | [terminal-app.h](terminal/terminal-app.h), [terminal-config.h.in](terminal/terminal-config.h.in), [terminal-gdbus.h](terminal/terminal-gdbus.h), [terminal-options.h](terminal/terminal-options.h) |
| Screen, widget, window and tmux interfaces | [terminal-screen.h](terminal/terminal-screen.h), [terminal-tmux.h](terminal/terminal-tmux.h), [terminal-widget.h](terminal/terminal-widget.h), [terminal-window.h](terminal/terminal-window.h) |
| Build status and update interfaces | [terminal-application-monitor.h](terminal/terminal-application-monitor.h), [terminal-build-id.h](terminal/terminal-build-id.h), [terminal-build-monitor.h](terminal/terminal-build-monitor.h), [terminal-freshness-client.h](terminal/terminal-freshness-client.h), [terminal-restart.h](terminal/terminal-restart.h), [terminal-update.h](terminal/terminal-update.h) |
| Build targets, shared generated enum and marshalling sources, test registration | [lib/xfce4-terminal/meson.build](lib/xfce4-terminal/meson.build), [meson.build](meson.build), [terminal/meson.build](terminal/meson.build), [tests/meson.build](tests/meson.build) |
| Native and tmux gestures, live drag under Xvfb, animation and motion contracts | [scroll-contracts.json](tests/scroll-contracts.json), [test-terminal-mouse.c](tests/test-terminal-mouse.c), [test-terminal-smooth-scroll.c](tests/test-terminal-smooth-scroll.c), [test-terminal-stream-selection.py](tests/test-terminal-stream-selection.py), [tmux-selection-contracts.json](tests/tmux-selection-contracts.json) |
| Clipboard, shortcuts, menus, paths and export contracts | [scrollback-copy-contracts.json](tests/scrollback-copy-contracts.json), [test-terminal-context-menu.c](tests/test-terminal-context-menu.c), [test-terminal-copy.c](tests/test-terminal-copy.c), [test-terminal-keys.c](tests/test-terminal-keys.c), [test-terminal-links.c](tests/test-terminal-links.c), [test-terminal-regex.c](tests/test-terminal-regex.c) |
| Foreground identity, build status and private-bus freshness replies | [application-build-contracts.json](tests/application-build-contracts.json), [application-monitor-child.c](tests/fixtures/application-monitor-child.c), [freshness_service.py](tests/fixtures/freshness_service.py), [freshness-test-service.h](tests/freshness-test-service.h), [test-terminal-application-monitor.c](tests/test-terminal-application-monitor.c), [test-terminal-build-monitor.c](tests/test-terminal-build-monitor.c), [test-terminal-freshness-client.c](tests/test-terminal-freshness-client.c) |
| Launch policy, tab discovery and standalone control | [launching-contracts.json](tests/launching-contracts.json), [test-terminal-launching.c](tests/test-terminal-launching.c), [test-terminal-launching.h](tests/test-terminal-launching.h) |
| Update protocols, isolated helper transactions, real Wayland handover and Show Info | [test-show-info-only.py](tests/test-show-info-only.py), [test-terminal-update-helper.py](tests/test-terminal-update-helper.py), [test-terminal-update-wayland.py](tests/test-terminal-update-wayland.py), [test-terminal-update.c](tests/test-terminal-update.c), [test-terminal-update.h](tests/test-terminal-update.h), [update-in-place-contracts.json](tests/update-in-place-contracts.json) |
| Test-only confirmation, worker simulation and shared helpers | [update_worker.py](tests/fixtures/update_worker.py), [terminal-test-utils.h](tests/terminal-test-utils.h), [update-confirm-module.c](tests/update-confirm-module.c) |
| Build numbering, Git-free exports and history fixtures | [fork-version-contracts.json](tests/fork-version-contracts.json), [test-fork-version.py](tests/test-fork-version.py), [test-history-versioning.py](tests/test-history-versioning.py) |
| Disabled scaling prototype: effect, configuration and metadata | [main.js](kwin-xfce4-terminal-scale/contents/code/main.js), [main.xml](kwin-xfce4-terminal-scale/contents/config/main.xml), [metadata.json](kwin-xfce4-terminal-scale/metadata.json) |

</details>

## Upstream and licence

This is an independent [fork](https://github.com/Terrydaktal/xfce4-terminal),
not an official Xfce release. Report fork-specific problems in this
repository. The [release notes](NEWS) include the configurable hyperlink
gestures. The upstream [GPL licence](COPYING) applies.
