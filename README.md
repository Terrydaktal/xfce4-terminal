# Xfce Terminal: The Workflow Fork

I forked [Xfce Terminal](https://gitlab.xfce.org/apps/xfce4-terminal) because
I wanted to keep its lightweight GTK interface while making it work better for
the way I use a terminal: long-running tmux sessions, Fish, coding agents, and
a KDE Wayland desktop. I wanted paths in output to be useful, selecting text to
work while output was still arriving, and a way to pick up a new build without
recreating the window and finding my place again.

Some of this can be configured in a shell or in tmux, but not all of it. The
terminal owns the rendered screen, the mouse selection, the clipboard
shortcuts, and the window. A shell alias cannot keep a drag alive while output
scrolls, recognise a path across two displayed rows, or hand an existing
window to a new executable. Those are the changes that justify maintaining
the fork.

## Smoother Scrolling and Resizing

- **Scroll live output and scrollback independently.** This fork bundles
  [SilkVTE](https://github.com/Terrydaktal/silkvte) so you can follow a
  command as new output pushes it up the screen. Both animations are on by
  default under **Preferences → General → Smooth scrolling**. Saved settings
  take precedence.
  - **Animate terminal output** uses 50 ms acceleration, 70 ms deceleration
    and a maximum lag of 20 rows during continuous output.
  - **Animate mouse wheel and touchpad** moves 9 rows per wheel notch over
    155 ms. With kinetic scrolling off, the touchpad takes 200 ms to settle
    on a row after a gesture.
- **Keep tmux's mouse reporting without giving up the desktop wheel setting.**
  Compatible local tmux sessions with `@xfce-wheel-integration` use the same
  rows-per-notch preference. The terminal sends that setting when the
  foreground job or preference changes, not on every notch. Mouse-aware
  programs still receive the original wheel events. Remote tmux, including
  Pi Opsec's guest tmux, keeps its own bindings and scroll distance.
- **Keep the text I'm reading on screen while I type.** If scroll-on-keystroke
  is enabled, ordinary typing no longer pulls the viewport to the bottom.
  Arrow keys and ordinary Enter still return it to live output when I want to
  navigate or submit.
- **Make window resizing responsive on KWin.** The character-cell resize
  increment hint caused severe lag when dragging an edge on my setup. Removing
  it avoids that interaction while retaining minimum window geometry. VTE
  still lays out a grid of whole rows and columns. This does not change the
  font metrics or add fractional application scaling.

## Selection, Clipboard, and Image Input

- **Keep selections intact during live output.** The private VTE build
  compares a drag's selected text before and after incoming output rather than
  comparing it to the previous clipboard selection. Unrelated output no longer
  cancels the drag. If the selected text actually changes, VTE still
  invalidates it rather than pretending the old text is there.
- **Make dragging work across the viewport and tmux history.** An ordinary
  drag selects text in verified local tmux shell panes and copy mode. Dragging
  to the top or bottom continues selecting as the viewport autoscrolls. On a
  compatible tmux server, a selection or held drag can follow the text into
  history, including partial lines and rectangular selections. Releasing the
  mouse finishes the selection without copying it or jumping to the bottom.
- **Let me choose who owns a mouse drag.** Normal mouse-aware applications keep
  their input. Under **Preferences > General > Clipboard**, enabling **Prefer
  text selection when applications capture the mouse** makes ordinary dragging
  select displayed text and Shift-drag gives input back to the application.
  Verified local tmux panes and the managed Pi Opsec viewer can show the
  terminal's right-click menu without disrupting scrollback or a selection.
  Shift+Page Up/Down can browse local tmux history instead of the outer
  terminal's buffer. Arbitrary SSH and Mosh sessions keep normal terminal
  handling.
- **Let Copy reach the program when it owns the selection.** The terminal copies
  its own selection first, then checks for a verified local tmux selection
  without clearing it. Otherwise the shortcut reaches the foreground program.
  With Copy bound to Ctrl+C, this lets Codex copy its own selection instead of
  having the key swallowed; at an ordinary prompt with nothing selected,
  Ctrl+C can still interrupt. A failed tmux selection query does not send a
  potentially destructive Ctrl+C to the pane.
- **Paste images into supported agents and drop images as paths.** A non-text
  clipboard can reach the clipboard handler of Codex, Gemini, or agy, including
  in the active local tmux pane. Ordinary text paste still uses the terminal's
  normal safeguards. For a native image drop, the terminal can save the data in
  a private temporary file and insert its quoted path as an argument.
- **Copy or save the entire buffer without dragging.** The Edit and right-click
  menus have **Copy All Scrollback**, **Copy All Scrollback as HTML**,
  **Save All Scrollback**, and **Save All Scrollback as HTML**. Plain text is
  useful for logs and scripts; HTML retains colours and formatting. Saving
  does not change the clipboard or move the viewport. These commands export
  the terminal's visible screen and retained history, not tmux's separate
  history buffer.

## Links That Act Like Files

Terminal output already contains the paths I need. I wanted to open a file,
find it in the file manager, or reuse it in a command without retyping it or
first copying it into another application.

| Action | Why it helps |
| --- | --- |
| Ctrl+click a file link or a selected path | Opens an existing file in its desktop handler, even if a program only printed plain text. Relative paths use the foreground program's directory, including a verified local tmux pane. |
| Ctrl+Shift+click a file or directory | Reveals the target in its parent directory. The configurable file manager, normally PCManFM, receives the `file://...?select=...` URI with the selection intact. |
| Right-click and choose **Copy Path** or **Copy Link** | Files produce usable filesystem paths, not percent-escaped URIs. Web links still copy their URL. |
| Double-click a link | Selects its whole displayed label rather than stopping at spaces, punctuation, or a wrapped line. Normal word selection is unchanged elsewhere. |
| Use the configured link-insert gesture | Inserts a safely quoted path as a shell argument, rather than treating spaces or parentheses in the name as shell syntax. If middle-click link insertion is enabled, it can do this in one click. |

The automatic matcher recognises absolute, home-relative, and project-relative
paths, including wrapped paths, names with spaces, and `file:line:column`
references. It avoids common false positives such as decimal values, code
fragments, and permission columns in directory listings. It checks the
foreground program when a link action is invoked rather than doing filesystem
or process lookups on every hover. Automatic path actions work in most
applications by default and can be excluded in editors such as Nano, Vim,
Neovim, and Emacs. Explicit OSC 8 links are separate; their destination
tooltips can be disabled without turning off the links.

Normal local files use their desktop associations. Files that should be
located rather than opened, such as executables or files with no suitable
handler, can be revealed in the file manager. For a missing path, an optional,
bounded [Unearth](https://github.com/Terrydaktal/unearth) lookup can find the
matching name under the current directory, including hidden, extensionless,
and non-UTF-8 names. Dotted Python test identifiers can resolve to the module's
file. The terminal does not guess a remote machine's working directory or
filesystem.

I also wanted middle-click to be deliberate: it can insert a link or paste a
terminal selection, but no longer pastes unrelated PRIMARY text onto a blank
area when there is no terminal selection. Directory insertion can carry a
configurable marker for a Fish handler, so the shell, not the terminal,
decides whether to change directory or just insert an argument.

## Keyboard and Desktop Behaviour

- **Use Ctrl+Backspace for word deletion.** It sends the same sequence as
  Alt+Backspace instead of collapsing to ordinary Backspace. This works in
  programs that already bind Alt+Backspace to word deletion, without changing
  single-character Backspace. Each program still decides what constitutes a
  word or a path segment.
- **Insert newlines in AI prompts without submitting.** Shift+Enter,
  Ctrl+Enter, and Alt+Enter send Ctrl+J to recognised Codex, Gemini, and agy
  processes. For a local tmux client the terminal preserves the distinct
  modified keys, and [the tmux fragment](contrib/tmux-modified-enter.conf) can
  translate them for the active agent pane. Ordinary Enter is unchanged.
- **Stop bells pulling attention away from another window.** Audible bell and
  window urgency are independent. Disabling **Visual bell** clears any
  outstanding bell urgency and prevents new bell events from setting it.
  Notification behaviour no longer depends on stale urgency being left behind.
- **Don't pass along an expired desktop activation request.** New terminal
  children do not inherit the terminal's `XDG_ACTIVATION_TOKEN` or
  `DESKTOP_STARTUP_ID`. Those values belong to the original launch, not later
  shell commands. The fork does not manufacture fresh tokens for commands
  typed in the shell or change KWin's focus policy.
- **Put the useful title first.** The application or project comes before the
  default `Terminal` label. A freshness indicator decorates only the stale
  component instead of replacing the title or duplicating the application name.

## Pick Up New Builds Without Losing My Place

I often rebuild the terminal or an agent while its window is still useful.
Closing everything to pick up the new executable loses the working directory,
layout, and sometimes the session. The fork distinguishes the terminal build
from the foreground application's build so I can see and update the right
component.

- **See what is outdated.** The title can mark the terminal and its foreground
  application independently. It compares a running build with the installed
  launch target, not with a version on the internet. For Pi the comparison
  can use the running runtime and extensions rather than Node's executable.
  Application Launcher owns the background checks so the terminal can use
  the result without running version commands while drawing or typing.
  A missing or ambiguous result is not labelled outdated.
- **Pick up a renderer-only rebuild.** The terminal also compares the private
  VTE image it actually loaded with the private library a new launch expects
  to use. A changed private VTE build marks the terminal outdated and enables
  **Update Terminal** even when the executable is unchanged. The replacement
  must load that library before the old window closes. System libraries do
  not affect the marker or the update action.
- **Update Terminal** replaces the window with the installed build. On KWin
  it restores verified placement and tabs, reattaches compatible tmux clients
  to the existing server and sessions, and restarts or resumes supported
  plain-terminal programs. It can resume the exact Codex conversation,
  restore working directories, and restore the tab's original title until
  the resumed program sets its own. A managed Pi Opsec viewer is reattached
  to its existing guest pane; that does not restart Pi in the VM.
- **Restart Fish** starts a fresh shell in the same working directory when
  its executable is outdated or its user configuration changed since startup.
  The patched Breeze decoration and Application Launcher show Fish in yellow
  for a newer config, or red in the decoration for an outdated executable.
  Shell-local variables are not retained.
- **Restart Pi** appears with a yellow Pi label when only extensions or the
  launch profile changed. **Update Pi** takes priority if the SDK changed.
  Both restart the exact session through the same verified supervisor, not
  by typing a command into the pane. A current Pi shows a disabled **Update Pi**.
- **Update Codex**, **Update Pi**, or **Update agy** updates
  the identified foreground program without replacing the terminal window.
  In tmux it targets the active pane's program, not another pane or the
  server. On a compatible Pi supervisor it can resume the same chat and retain
  the draft. In Pi Opsec it compares builds inside the guest and only enables
  the restart if the guest Pi has a cooperative restart channel.
- **Show Info** opens just Application Launcher's information window for this
  terminal. I can inspect the process tree, launch path, and running build
  without opening the main launcher or guessing which of several windows with
  the same title I am looking at. Expanding **Check system libraries** inspects
  the selected terminal's loaded system libraries for files replaced on disk.
  This is separate restart advice, not a terminal build update.

Update actions use the installed build: they do not fetch commits or compile
code. A click starts the verified operation without a second confirmation
dialog. The terminal owns the window and PTY, Application Launcher's daemon
owns restart policy, and KWin handles placement. The updater checks the target,
can refuse busy or ambiguous sessions, and does not force-kill a program.
A tmux server keeps its running programs when the terminal viewer is replaced;
a plain-terminal application really restarts. Its old memory, shell variables,
terminal scrollback, and unsaved work are not transferred. The daemon leaves
local recovery records when an operation fails.

## Independent Launches and Exact Window Control

- **Choose a separate terminal process once in Preferences.** Under
  **Advanced > Launching**, the separate-process setting applies to desktop,
  shell, and shortcut launches. A new process can pick up a freshly built
  binary without sending the request to an old server. `--disable-server` and
  `--enable-server` override it for one launch. The repository wrapper also
  resolves symlinks to the actual build tree instead of looking for the binary
  next to the symlink.
- **Keep desktop control working without a shared terminal server.** Each
  process advertises a D-Bus instance. `ListTerminals` exposes lifetime window
  and tab IDs, titles, working directories, process IDs, and PTY identity,
  so a controller need not guess from the window title. `SendEnter` and
  `SendYes` can send Enter or a literal `y` to an exact same-user tab without
  taking desktop focus. Sending `y` does not also submit it. The control API
  does not offer arbitrary text injection.
- **Restart an exact tab without rebuilding its widget.** The transactional
  tab restart API lets a same-user controller prepare, commit, or cancel a
  verified handoff. This gives Application Launcher a way to preserve the
  window and tab while switching programs, instead of killing whichever
  process happens to have a matching name.

## Building and Identifying This Fork

In a Git checkout, Meson follows an existing GTK3 SilkVTE build in
`../vte/build` or `../silkvte/build` (in that order). Source archives and
checkouts without a local build use a checksummed
[private SilkVTE source archive](subprojects/vte.wrap).
The pinned revision includes the scrolling and selection fixes directly.
Neither build replaces the system VTE library.

To try the build locally, run

```sh
meson setup build -Dpatched-vte=true
meson compile -C build
./build/terminal/xfce4-terminal --disable-server
```

### Follow a local SilkVTE build

Build SilkVTE's GTK3 library first, then configure the terminal. To select
a particular **build directory** explicitly instead of using discovery,
run these commands for an existing terminal build:

```sh
meson setup --reconfigure build
meson setup --reconfigure build -Dsilkvte-build="$HOME/repos/vte/build"
meson compile -C build
```

For a fresh build, pass the same `-Dsilkvte-build` option to `meson setup build`.
Meson remembers this choice in the build directory. The build-tree terminal
follows the standalone `src/libvte-2.91.so.0` symlink, including uncommitted
builds. After rebuilding SilkVTE, start a new terminal process or use
**Update Terminal** in an existing window. No terminal rebuild is needed
for compatible renderer changes. Keep the standalone build available.

Packaged installs take a private snapshot rather than depending on a developer's
home directory. Clear the option with `-Dsilkvte-build=` to return to the
pinned archive. `-Dpatched-vte=false` with no local build uses system VTE
and omits the private renderer features. No VTE override is exported to
shells launched by the terminal.

Versions distinguish upstream ports, full-history rewrites, fork commits, and
rebuilds of the same revision so the label tells me what actually changed.
A GitHub source archive embeds the exact commit but uses `archive` in place of
the unavailable commit count instead of inventing one. See
[FORK-VERSIONING.md](FORK-VERSIONING.md) for the format and export details.

The [tests](tests/) cover the private renderer, link matching and routing,
clipboard handling, tmux selection, and update handoffs. GUI tests use
disposable sessions and require the appropriate Xvfb or KWin test tools.
The [fork base](FORK-BASE) records where the fork history starts; the Git log
has the individual changes and their regression tests.

### Verify scrolling against both renderers

[The combined runner](tests/verify-scrolling.py) takes a configured SilkVTE
build with GTK3 and tests enabled and a configured private Xfce Terminal build.
It compiles both, runs both complete Meson suites and repeats the renderer
checks using the exact private library from the terminal build. Release builds
keep GLib assertions enabled in the test programs.

Use a machine with Xvfb, xdotool, D-Bus, KWin Wayland, Fish, the shared
application launcher and the current tmux fork on PATH. Supply the older tmux
build for compatibility coverage. With sibling checkouts, run

```sh
TEST_TMUX_LEGACY=/path/to/older/tmux python3 tests/verify-scrolling.py ../vte/build build
```

The runner creates temporary home and XDG directories and private displays.
It fails for missing [required cases](tests/scroll-contracts.json), skipped
protocol checks or a private library mismatch. Each build writes Meson results
to `meson-logs/testlog.json`. The final private-library runs print their results
to the terminal. A full run takes several minutes.

Related source lives in [the terminal](terminal/), [the lifecycle
helpers](terminal/update/), [the Meson subprojects](subprojects/), and [the
versioning scripts](scripts/). The [archived KWin scale
experiment](kwin-xfce4-terminal-scale/) is disabled: it broke input targeting
and window geometry, so it is not a supported feature.

This is an independent fork, not an official Xfce release. For changes and
issues specific to the fork, use [this repository](https://github.com/Terrydaktal/xfce4-terminal).
It retains the upstream [GPL licence](COPYING).
