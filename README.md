[![License](https://img.shields.io/badge/License-GPL%20v2-blue.svg)](https://gitlab.xfce.org/apps/xfce4-terminal/-/blob/master/COPYING)

# xfce4-terminal

Xfce Terminal is a lightweight and easy to use terminal emulator application
with many advanced features including drop down, tabs, unlimited scrolling,
full colors, fonts, transparent backgrounds, and more.

----

### Homepage

[Xfce4-terminal documentation](https://docs.xfce.org/apps/xfce4-terminal/start)

### Changelog

See [NEWS](https://gitlab.xfce.org/apps/xfce4-terminal/-/blob/master/NEWS) for details on changes and fixes made in the current release.

### Performance Issues

Xfce Terminal is based on the Vte terminal widget library, just like
gnome-terminal. Vte is probably not the fastest terminal emulation library on
earth, but it's one of the best when it comes to Unicode support, and not to
forget, it's actively developed.

### Building with Private VTE

The default build uses VTE 0.84.1 with the private patches listed
in `subprojects/vte.wrap`. Meson downloads the checksummed archive for a Git
checkout or source archive. Build and try it without installing over the
system terminal or reusing an already-running server:

```sh
meson setup build -Dpatched-vte=true
meson compile -C build
./build/terminal/xfce4-terminal --disable-server
```

For local development, keep the VTE fork in a sibling checkout named `vte`.
Edit the renderer there. Before Meson setup, link it under the directory name
listed in the wrap:

```sh
vte_directory=$(sed -n 's/^directory = //p' subprojects/vte.wrap)
ln -s ../../vte "subprojects/$vte_directory"
```

If Meson has already extracted a source directory at that path, preserve any
local edits and move the directory aside before linking. Use a fresh build
directory when switching sources so the previous build does not reuse stale
objects. The link is local and ignored by Git. To test the patched archive instead
of local edits, build without the link. Changes only affect new terminal processes.

The build-tree executable loads its matching library using Meson's build RPATH.
Installation places the library under `libdir/xfce4-terminal`, with an
executable-scoped `$ORIGIN` RUNPATH. No `LD_LIBRARY_PATH` is exported into child
shells, and the system VTE is unchanged. The executable requires a marker symbol
from the patched library, so a missing private library cannot silently fall back
to the unpatched system copy. `-Dpatched-vte=false` selects system VTE and omits
the private scrolling, selection and HTML export features.

### Smooth Scrolling

Go to **Preferences -> General -> Smooth scrolling**. The two animations are
independent and off by default:

- **Animate terminal output** smooths text moving up as new output arrives.
  Acceleration and deceleration control how the motion starts and stops.
  **Maximum lag (rows)** limits how far the animation trails continuous output;
  a single large redraw may briefly exceed the limit.
- **Animate mouse wheel and touchpad** smooths manual scrolling. **Rows per
  wheel notch** sets the scroll distance, and **Wheel animation time** sets the
  duration of a single step. **Touchpad settle time** controls how quickly the
  viewport settles on a row when kinetic scrolling is off.

**Rows per wheel notch** also applies to history in compatible local tmux
sessions configured with `@xfce-wheel-integration`. The terminal publishes the
step on the first wheel event after the foreground job or the setting changes;
ordinary notches do not run additional tmux commands. Mouse-aware applications
still get the original wheel events. Turning wheel animation off restores the
tmux server's default step. SSH, Mosh, and guest tmux sessions such as Pi Opsec
keep their own scroll distance.

### Selecting Text During Live Output

In the private VTE build, ongoing output no longer cancels a drag just because
it differs from the previous PRIMARY clipboard selection. VTE compares the
active selection immediately before and after each input batch instead. Changes
to the selected text still invalidate the drag. Clipboard ownership changes
when the gesture finishes, as before.

`meson test -C build --no-rebuild terminal-stream-selection` exercises real PTY
output and mouse dragging on a private Xvfb display. It checks wheel scrolling,
autoscroll above the viewport, continued output, clipboard contents on release,
and selection invalidation when the selected text actually changes. The test
requires Python with PyGObject, `xvfb-run` and `xdotool`; it uses synthetic text
and never sends input to an existing terminal window.

### Launching

**Preferences -> Advanced -> Launching** contains **Start each terminal launch in
a separate process**. The `/misc-run-in-separate-process` boolean in the
`xfce4-terminal` Xfconf channel applies before launch forwarding, whether the
executable is started by a desktop launcher, shortcut, shell or another program.
It affects future invocations only, not windows or tabs already open. The
upstream default remains process reuse (the checkbox is off).

`--disable-server` forces a separate process; `--enable-server` requests reuse of
an existing launch server, starting a new server if none exists. Both override
the saved preference, and the last flag wins when both are supplied. Arguments
to a child command after `--execute`/`-x` or `--` are not terminal overrides.
Separate processes still expose their instance D-Bus control API, including
`ListTerminals()` and `SendEnter()`.

The repository wrapper no longer forces `--disable-server`, so the checkbox is
effective for wrapper launches too. It still supplies the launch-path metadata
used below; direct executable launches do not require that metadata.

### Fork Versions

Public versions use `UPSTREAM-forkREBASES.HISTORY_REWRITES.COMMITS-BUILD`,
for example `1.2.0-fork1.2.57-0`. Rebases/upstream ports and deliberate whole-history
rewrites have separate explicit counters; amendments increment neither. The last
field is the complete first-parent fork commit count after the excluded upstream
`FORK-BASE`, without decimal carry or a 99/999 limit. `FORK-HISTORY.json` records
the best-effort historical seeds and future explicit events.

`bash scripts/bump-version.sh rebase --base COMMIT --upstream VERSION` records
a completed upstream upgrade. `bash scripts/bump-version.sh history` records a
whole-history reconstruction. Neither performs Git history operations or commits.
Normal Meson builds refresh the compiled label and reserve a locked, revision-
scoped build number; each new commit hash, including an amendment, starts at zero.
Dirty rebuilds keep the same commit's sequence. Existing counters are preserved.
Configuration, dry runs and
`meson test --no-rebuild` allocate nothing; existing processes are not restarted.

See [FORK-VERSIONING.md](FORK-VERSIONING.md) for metadata, ledger, build state,
Git-free exports and regression coverage.

### Outdated Running Builds

When the local executable that would be launched next has a different GNU ELF
build ID from this running process, the window title strikes through only its
`Terminal` label using Unicode combining strokes. Fresh titles are unchanged.
If a shell or application supplies a title without that label, a struck-through
`Terminal` suffix is added while outdated; application, project and tab titles
are otherwise preserved. The indicator clears if the original build is restored.

`applicationlauncherd` owns freshness status for both this terminal and its
foreground application. The terminal subscribes asynchronously to the daemon's
`/Freshness` D-Bus interface and renders cached results; it does not run a second
foreground build checker. The daemon checks subscribed targets every two seconds,
reuses unchanged ELF identities, and expires subscriptions after 60 seconds unless
renewed (the terminal renews every 20 seconds). No candidate programs, network
queries or version commands are executed. Missing, unreadable, partial or
unsupported executables produce `unknown`, not an outdated marker. If the daemon
is absent, incompatible or restarts, daemon-derived markers clear until a valid
reply arrives; there is no local title-checking fallback. Rendering of combining
strokes depends on the titlebar font.

The repository launcher retains its unresolved entry path so repointing
`~/.local/bin/xfce4-terminal` to another repository build is detected too. Its
private `XFCE4_TERMINAL_LAUNCH_PATH` and `XFCE4_TERMINAL_LAUNCH_KIND` variables
are consumed before GTK starts and are not passed to the shell. Opening a window
with this rebuilt version enables the integration; already-running older binaries
cannot acquire it without restarting. The terminal's local build monitor remains
solely for Update in Place availability and independent replacement validation;
restart policy and transaction coordination use the daemon's lifecycle API.

### Application Build Indicators

The terminal also tracks the active tab's local native application, including
Codex without any Codex-side title/build-monitor patch. When its running GNU ELF
build ID differs from the current executable at its launch entry, only the
application label is struck through. If that label is absent, a struck-through
application label is prepended; unrelated title text and the raw OSC/tab title
are preserved. The application's marker and the terminal's own `Terminal` marker
are independent. Legacy application-generated strokes on an explicit app label
are normalized rather than doubled, and removed once the application is known
to match the current local build. Command-and-directory labels such as
`fish ~/project` are decorated in place rather than adding a second app name.

Each window checks its active foreground process every two seconds in a worker,
not during typing, drawing, output or hover. The resolver follows local tmux's
active pane and bounded shell/runtime wrappers to a unique native application.
PID start time and executable inode guard against process reuse and same-PID
`exec`; switching tabs invalidates pending checks immediately. A stable process
retains its launch entry and sends a pinned PID/start-time/device/inode identity
to the daemon. Reports are bound to that target and the daemon's unique bus owner;
generation checks reject delayed replies from older targets or older inspections.
The daemon performs the running/on-disk comparison off its D-Bus dispatcher.

Launch checking uses the application's own executable/arguments and, where it
identifies that same executable, its own PATH. It never chooses an unrelated
installation from the terminal's PATH, executes `--version`, parses arbitrary
wrapper scripts or contacts a network service. Absolute native launch entries and
identified launch symlinks are retained across replacements. Remote SSH/Mosh,
ambiguous wrapper children, interpreted applications without an identifiable
native child, and images without GNU ELF build IDs remain unmarked. This is a
comparison with the current local launch target, not an upstream update check;
it does not restart, update or send input to the application.

`meson test -C build terminal-freshness-client terminal-application-monitor
terminal-copy` covers protocol failures, daemon restart, reply ordering and title
integration on private session buses (GUI checks need Xvfb or a test display).
To test the actual Rust service instead of the independent test oracle, build
Application Launcher's `freshness-service` example with `cargo build --release
--example freshness-service`, then set `TERMINAL_TEST_FRESHNESS_SERVICE` to its
absolute executable path when running those tests. The example serves the real
daemon module on the private bus and is not installed as a user service.

### Updating From the Context Menu

Application Launcher can separately replace a supported program in an existing
tab through `PrepareTabRestart(tab_uuid, child_pid, argv, cwd)`, followed by
`CommitTabRestart(tab_uuid, token)`. Preparation disables input and holds the tab
open without signalling its child. Tokens belong to the preparing D-Bus
connection; callers must belong to the same user. `CancelTabRestart` cancels an
uncommitted handoff, and `GetTabRestartStatus` reports its result. Preparation
expires after five minutes; committed shutdown/spawn has a ten-second deadline.
There is no force-kill. The original widget, window and tab UUID stay in place;
the replacement binary is checked against the prepared file identity. A caller
must separately verify program/session recovery and absence of unrelated jobs.
Whole-window updates and tab replacement cannot operate on the same window
concurrently. This API is acquired only by running the rebuilt terminal binary.

Right-click anywhere in a normal terminal window and choose **Update Terminal**
to replace that whole window with the current local launch target. The action
always remains visible: it is greyed out when the target matches the running
build, has not been checked yet, or is missing, incomplete, unreadable or not
executable, and enabled when a different usable build is detected. An open menu
tracks the build monitor's background availability checks; no disk reads or
version commands run on the GTK thread. The stale title can remain marked while
an update target is temporarily unavailable, but the restart action stays disabled.

**Update Codex**, **Update Fish**, **Update Pi** or **Update agy** instead updates the
detected foreground program without replacing the terminal window. In tmux, the
entry follows the active pane's program, not the tmux client or server. It is
hidden when there is no supported target, and disabled when the application is
current or its update status is unknown. Pi is checked against its process-bound
runtime and extension receipt, not Node's ELF. Preview and execution recheck it
and refuse redundant updates even from an older terminal menu.
The menu click authorizes the update without another confirmation dialog. The
daemon still verifies the exact process. If preview reports busy or unverified
Codex activity, nothing restarts. The launcher GUI need not be open.

Pi updates reuse a compatible Radiance supervisor through Pi's private,
exact-session restart endpoint, preserving the unsent draft. Older Pi processes
without that endpoint, changed supervisor components and pinned launchers use
full replacement. After a cooperative request is sent, failures are reported
without attempting another disruptive restart.

In a managed Pi Opsec window, **Update Pi** compares the running and installed
releases inside the guest, not the desktop Pi build. It only restarts Pi in its
existing guest tmux pane and chat. A session without the cooperative restart
socket remains disabled, even if a newer guest release is installed.

The terminal owns window/tab/PTY mechanics, not application restart policy. Its
bundled `terminal/update/terminal-update-helper.py` runs in an independent user
scope and requests a versioned transaction from `applicationlauncherd` at
`/Lifecycle`. The launcher's GUI need not be open, but its updated daemon must be
available. The shared lifecycle backend owns application adapters, exact-session
identification, graceful shutdown, durable recovery and verification. This is the
same policy used for individual Fish/Codex and whole-tmux-server updates.
The helper requires system Python 3.11+, PyGObject/Gio and KWin on the session bus.
A temporary KWin script restores this window's placement and supported state;
it installs no persistent script or shortcut. Drop-down terminals and windows
whose saved normal geometry cannot be recovered are refused.

Every tmux tab launches the latest installed client and reattaches to its exact
surviving server/session. Protocol compatibility and attachment options are checked
before handover. The replacement is verified before the original closes, so the
tmux server and programs inside tmux stay running; updating them is a separate action.
For non-tmux tabs the startup helper restores the raw per-tab OSC title once,
before executing the restarted program. This keeps shell-supplied titles such
as `htop ~` and `nvtop ~` without copying the old window's `Terminal` build
indicator or freezing later application title updates. `ListTerminals()` exposes
the optional `terminal_title` field for this purpose. When an older terminal
cannot supply it, htop/nvtop get a command-and-directory fallback. Literal `%`
characters are not interpreted as title templates; control sequences and
oversized titles are rejected before starting the replacement.
All update menu actions start after verification without a confirmation dialog;
the menu click authorizes the operation. For non-tmux or mixed windows, programs
restart/resume and terminal scrollback, shell variables and unsaved/in-flight
work can be lost. Failure dialogs still report refused or unsuccessful updates.
Supported replay includes Fish/Bash/Zsh shells,
htop, nvtop and Codex's exact recoverable session ID. Arbitrary
programs, SSH jobs, incomplete metadata and ambiguous window identities are
refused rather than guessed. An ordinary app cannot have its process memory
transferred into a new terminal.

The lifecycle backend saves private fsynced plans, journals and reports under
`$XDG_STATE_HOME/applicationlauncher/lifecycle/<operation-id>/`. Each plan records
exact process/session identities, placement, directories and literal argument
arrays. Live launches use open descriptors for the latest installed supported
application executables. Fish, Codex, htop and nvtop restart on those builds;
Codex resumes its exact conversation and returns to the latest installed Fish
when it exits. Selected launch paths and file identities are rechecked after
confirmation and before interruption. Original executable images, including
deleted builds, stay pinned during handover for recovery. Neither native nor
compatibility updates copy or hash
executables. Recovery records are metadata, not binary backups: an unlinked
image cannot be recovered after its last process and descriptor holder exit.
Existing recovery-image caches are left untouched.
Recovery records identify the selected and original builds; descriptor paths are
usable only while their holder survives. These do not capture process memory,
loaded libraries or shell state.
Terminal helper logs and `.status.json` reports remain under
`$XDG_STATE_HOME/xfce4-terminal/updates/`. Existing launcher snapshots are not deleted.
The replacement starts minimized. Its binary, tab identities, startup gates and
placement and resumed applications must verify before the original closes. The
native window hold keeps old non-tmux tabs open after their children exit.
Prepared commands cannot execute until the coordinator releases their gates;
tmux reconnects to its exact existing server/session without restarting its apps.
No process is force-killed. Failures report the actual mismatch,
including early process exit and its error output, instead of only a generic timeout.
An unchanged monitor preserves exact coordinates, even beyond a screen edge.
Missing/changed monitor metadata, tab/process changes or a retargeted launch entry
invalidate the operation. This is restart/resume, not migration of process memory.

Preparation and progress checks run off the GTK thread and only after invoking
the action. Duplicate clicks do not start duplicate updates. The request
is bound to this process's lifetime window UUID and a private helper bus owner.
Only that helper can authorize closing this window. Replacements preserve the launch
entry metadata, including a symlink to the repository wrapper, for future build
checks and updates. This does not fetch Git updates or build the source: rebuild
first with `meson compile -C build`.

The D-Bus interface exposes `GetUpdateStatus(window_uuid)`,
`UpdateInPlace(window_uuid)` and the capability-advertised
`UpdateInPlaceWithConsent(window_uuid, true)`. Both return the same terminal-owned
helper service; observers can read `GetStatus()`. Only its bound helper can hold
or close the original window. Prepared operations use a private token and unique
D-Bus owner; arbitrary observers cannot substitute commands or commit a handover.
Confirmed lifecycle workers run independently of the daemon and retain durable
reports across daemon restarts. A shared lock excludes overlapping updates and
restores. Failure leaves recovery evidence and never blindly repeats a restart.
Application Launcher's daemon can also replace older windows without `UpdateInPlace`
or `HoldForUpdate`, using normal CLI startup and exact KWin placement/close.
The terminal's own update menu selects this same compatibility backend when its
running process lacks window-hold support; no one-time manual restart is required.
Its helper continues to provide authorization and status while the daemon verifies
the exact original window, tabs and launch target before staging the replacement.
`ListTerminals` remains useful read-only metadata, not an updater requirement.
Without it, only a single unambiguous window/PTY session can be reconstructed;
unsupported or ambiguous sessions are refused before shutdown. An old non-tmux
window may auto-close after its child exits, so the daemon stages its correctly
placed replacement first and retains recovery records on failure. There is
no persistent PTY server and no transfer of a running non-tmux application's memory.
Isolated GTK tests use a private bus and Xvfb; backend and software-KWin integration
tests use disposable programs, sessions and homes, never the user's desktop windows.

### Local Path Hyperlinks

This fork can detect local file paths in output when the foreground PTY
application is permitted by the `misc-auto-detect-file-path-apps` preference.
The default is `*` (all applications), including Fish and Pi. The separate
`misc-auto-detect-file-path-excluded-apps` preference excludes Nano, Vi/Vim
(including View and restricted variants), Neovim, Emacs and Emacsclient by
default. Both lists are editable in Preferences beside automatic path detection;
use an empty exclusion list to permit every application, or replace `*` with
semicolon-separated names for a stricter allowlist. Explicit OSC 8 links are
unaffected by these lists. Existing files open through their normal desktop
handler; files that need selection are
opened through the executable named by `misc-hyperlink-file-manager` (normally
`pcmanfm`). Missing paths use the optional `unearth` fallback asynchronously.

The fallback accepts hidden and extensionless names, uses a case-sensitive
search, preserves non-UTF-8 filename bytes through Unearth's lossless `%XX`
transport, and ignores stale results from a superseded click. Searches are
bounded by a two-second Unearth timeout rather than an arbitrary result limit.
Python test identifiers in the conventional
`package.module.Class.test_method` form can resolve to their module file.

The matching path requires an Unearth build that supports `--case-sensitive`
and `--lossless-paths`; the forked Unearth source in `/home/lewis/Dev/fsx`
provides these options.

VTE does not retain the process that originally emitted screen content, so the
foreground-process policy is evaluated at click time rather than against
the historical producer of a line. The check includes processes in the same
foreground job, so Bash-wrapped agents work without allowing every Bash job
in a strict allowlist. Any excluded member overrides an allowed wrapper.
Background jobs and other tmux panes cannot allow or exclude the active job.
The process-group traversal has a 50 ms fail-closed budget and does not run
during output, ordinary typing or pointer movement. VTE's regex underlining
is independent of this click-time policy.

Local paths can continue across rows after a slash or a hyphen in a slashed
path, including indented continuations and padding after a slash before the
row break. A row beginning with a complete Unix
permission token such as `drwxr-xr-x` is treated as a separate listing entry,
not a continuation of the preceding directory. This also applies to displayed
`file://` and other URI matches, without changing explicit OSC 8 targets.
Relative directory labels such as `.debug/` are recognized on their own.
Parenthesized rooted paths such as `(/home/lewis/Music/Album Covers)` can include
spaces and span rows. Clicking requires the full path to exist.
Line references such as `docs/README.md:46` and `src/lib.rs:46:2` underline the
suffix and open the underlying file if no literal filename matches.
The boundary guard uses only the displayed text, without filesystem or process
lookups during hover.

For local tmux clients launched with an explicit absolute `-S` socket (including
tmux-simple), path resolution now follows that client's active pane. A bounded
read-only query to the same tmux binary maps the client PID to its pane; `/proc`
then supplies the pane's foreground process and current working directory.
This preserves the application policy and resolves relative paths against
the program's directory rather than the tmux attach command's old directory.
Queries happen only during a path action, with a 250 ms timeout. Missing or
unresponsive sockets fail closed; no server is created and no shell is invoked.
This does not guess a remote SSH/Mosh machine's filesystem or resolve clients
using implicit/default tmux sockets.

Explicit OSC 8 links also need tmux's `hyperlinks` terminal feature. tmux-simple
enables it for desktop attachments. After updating this fork, open a new
terminal window and reattach to the existing session; the session's programs
do not need restarting. Ctrl+click opens the file; Ctrl+Shift+click retains the
existing parent-directory-and-selection action. Mouse reporting remains enabled
for normal application clicks and scrolling.

The `test-terminal-links` build target exercises those actions through an actual
tmux-simple server, a real widget, and temporary application/file-manager
recorders. It is driven by `~/repos/tmux/tests/test_hyperlinks.py` with a
private HOME/XDG tree, Xvfb and D-Bus; it must not run against the real desktop.

Double-clicking an OSC 8 hyperlink or an automatically detected link selects its
whole displayed span, including spaces, parentheses, Unicode text, and wrapping
across visible rows. Selection follows the label's boundaries rather than the
target URI's punctuation, so `/trash/(agy)name+archive` is not split after `(agy)`.
Quoted paths detected by the regex retain their enclosing quotes in the selection.
Normal word-separator settings are left unchanged. Boundary checks run only on
double-click; they do not add filesystem checks or output/hover processing.

### Mouse Selection With tmux

In an attached local tmux shell, non-mouse-aware pane or tmux copy mode, ordinary
left-button selection automatically uses XFCE's native selector. Double-click
selects the same complete word or displayed hyperlink as outside tmux, without
waiting for tmux's triple-click timer. Selection alone does not copy to the
clipboard. Mouse-aware applications retain their clicks; Termux and remote
SSH/Mosh attachments are unchanged.

With the rebuilt tmux server, the first unmodified wheel scroll transfers a
completed native selection into tmux's history using its exact cell boundaries.
The highlight follows the text offscreen and back, including wrapped links and
rectangles, and stays selected when returning to the live bottom. Starting a new
selection clears the previous highlight; typing resumes the live pane as before.
Scrolling never copies text. This handoff requires the fork's `select-range`
copy-mode command; updating only the terminal or tmux client cannot add it to an
already-running older server. Existing sessions are not restarted automatically.

While dragging, reaching the first or last row scrolls and keeps extending the
selection, even when the pointer stops moving. Moving back inside or releasing
stops autoscroll. Plain terminal windows scroll retained history while keeping
the real pointer column; partial-line selection remains stable when there is no
history left to scroll. Local
tmux windows hand the exact anchor and held gesture to the rebuilt tmux server.
This also preserves Ctrl-drag box orientation. Release only finishes the
highlight: it does not copy or jump to the bottom. Horizontal selection on an
edge row alone does not start autoscrolling.

Turning the wheel while holding a native drag hands it to tmux before the
viewport moves. You can keep scrolling and extending the same selection,
including a Ctrl-drag box. On an older fork server with only the released-range
command, XFCE starts a regular tmux drag at the selected corners. This requires
the fork's selection-only mouse bindings: if release would copy or the bindings
are unrecognized, XFCE keeps the local highlight instead of replaying a click.

General > Clipboard has a "Prefer text selection when applications capture the
mouse" option (`misc-prefer-mouse-selection`, disabled by default). When enabled,
ordinary left dragging makes a terminal selection that can be copied with the
configured Copy shortcut. Keep tmux's `mouse on`: wheel events still reach tmux
and browse its history. Shift-left dragging sends mouse input to the application
instead. Existing hyperlink shortcuts take priority over selection handling.

This selects text currently displayed by tmux; selections spanning multiple pages
of tmux's history still require tmux copy mode. It does not change Termux's Android
keyboard or touch handling.

### Right-Click Menus With tmux

The context menu starts with **Show Info**, **Preferences**, **Update Terminal**,
and an application update when applicable, followed by a separator and the
link/open actions.
Open Link appears directly above Open Tab in the same section, with a themed
open icon. Paste Selection uses the themed paste icon.
Link-specific copy actions (Copy Link Address, Copy Path or Copy Email Address)
appear below Copy and Copy as HTML, before Copy All Scrollback. They use the
themed copy icon even when menu images are otherwise disabled.
**Show Info** opens Application Launcher's
existing information window for this terminal, starting an info-only GUI if
needed; only the information window is shown. Its menu icon uses the theme's
monochrome symbolic information action. The request passes the terminal PID and
lifetime window UUID, not the foreground program or
whichever window is focused later; ambiguous or closed windows are not guessed.
The launcher needs the matching `--show-terminal-info PID WINDOW_UUID` support.
`python3 tests/test-show-info-only.py LAUNCHER_BINARY TERMINAL_BINARY` verifies popup-only
startup, forwarding, errors and cleanup under a private KWin/session bus, without
restarting existing user windows.

At a shell or another non-mouse-aware pane, ordinary right-click opens XFCE's
configured context menu, including Preferences and these window actions. It also
works while reading or selecting tmux history, without clearing the selection or
moving the viewport. Mouse-aware applications retain right-click input; Shift+right-click
opens the terminal menu instead, just as outside tmux.

The terminal checks the active pane of its attached local tmux client, using the
existing owner-checked explicit `-S` socket and 250 ms query limit. Unmodified
left-button presses and right-click perform this query. If the
pane cannot be verified, normal VTE handling remains in force and Shift+right-click
is still available. The locally identifiable Pi-opsec viewer also uses the
configured XFCE action on ordinary right-click, even though its tmux runs in the
guest. Other SSH/Mosh sessions keep normal VTE handling.
The entire locally handled press/motion/release stays local, so no orphan mouse
release reaches the application. No tmux configuration or server restart is needed;
open a window using the rebuilt terminal to activate the change.

`test-terminal-context-menu` uses a real widget and private tmux/PTY fixtures to
check shell, application, Shift, history-selection and Pi-opsec routing under Xvfb.

### Copy Shortcuts And Application Selections

The Copy accelerator consumes the key only when there is text to copy locally.
A native VTE selection is copied first. For a local tmux client with an explicit,
owned `-S` socket, an existing history selection is copied using
`copy-pipe-no-clear`, targeting that client and pane. This preserves both its
selection and viewport, without sending Ctrl+C to the program. The socket lookup
and copy request are each bounded to 250 ms and run only on Copy, not on ordinary
typing or mouse movement. A failed local tmux query consumes Copy rather than
risk interrupting a program whose selection ownership could not be checked.

Otherwise the original shortcut reaches the foreground application. This matters
when Copy is bound to Ctrl+C: Codex draws its own selection, so VTE reports no
selection. Consuming the accelerator in that case used to prevent Codex's copy
handler from running. Without a selection, Ctrl+C can still interrupt the program.
Forwarding the shortcut does not itself provide an application clipboard backend
or add OSC52 support to VTE. A terminal-owned Shift+drag selection can always be
copied locally, including over SSH.

The right-click and Edit menus place **Copy All Scrollback** and **Copy All
Scrollback as HTML** directly below **Copy as HTML**, with copy icons. Both work
without a prior selection and include the visible screen plus all retained
terminal scrollback. HTML preserves colours and formatting; plain-text
destinations receive HTML source, as with Copy as HTML. These actions copy the
terminal's own buffer, not tmux's separate history.

**Save All Scrollback...** and **Save All Scrollback as HTML...** follow those
copy actions in both menus, with save icons, replacing **Save Contents...**.
They open a save dialog in the tab's working directory with default names
`scrollback.txt` and `scrollback.html`. Text exports contain plain UTF-8 text;
HTML exports are standalone UTF-8 documents preserving colours, bold text and
escaped markup. Both export the active tab's visible screen and retained history,
not tmux's separate buffer. The exporter does not use or replace the clipboard,
send input to the child or change scroll position. Cancellation leaves files
untouched, overwriting requires confirmation, and write/close errors are reported.
Full-buffer HTML export uses a read-only hook in the bundled private VTE so
discarded history and relative/pixel scrollbar coordinates cannot truncate the
export. Builds explicitly configured with `-Dpatched-vte=false` retain text saving
but disable this HTML save action; the system VTE installation is never changed.

`test-terminal-copy` exercises the actual window accelerator and PTY, including
application highlighting, native selection precedence, full-scrollback exports,
menu ordering and icons, and an isolated tmux server. Run GUI tests under Xvfb,
serially to avoid shared clipboard ownership:

```sh
xvfb-run -a meson test -C build --num-processes 1 --print-errorlogs
```

The installed launcher disables XFCE's shared server. Open a new terminal window
after rebuilding and reattach the existing tmux session; the running tmux server
and its jobs do not need restarting for this shortcut change. Application clipboard
delivery is separate: tmux-simple's application-clipboard patch requires a freshly
started patched tmux server; reattaching cannot upgrade a running old server.

### Modified Enter With tmux

When tmux owns the terminal's foreground process group, Shift+Enter, Ctrl+Enter
and Alt+Enter are sent as distinct CSI-u keys instead of being collapsed to Enter.
Add this to `~/.tmux.conf`, adjusting the repository path if necessary:

```tmux
source-file "$HOME/repos/xfce4-terminal/contrib/tmux-modified-enter.conf"
```

`contrib/tmux-modified-enter.conf` maps these keys to Ctrl+J only when tmux's active
pane command is `codex`, `gemini`, `agy`, or a hyphen-suffixed version of those
names. Other applications receive the original key using their normal tmux key
encoding. Ordinary Enter is not rebound. This uses tmux's own pane metadata, not
per-key shell commands or guesses based on window titles. An interpreter reported
only as `node` is deliberately not treated as an AI CLI.

Load the fragment into an existing server, then attach from a newly opened
patched terminal window:

```sh
tmux source-file ~/repos/xfce4-terminal/contrib/tmux-modified-enter.conf
```

Existing tmux sessions do not need restarting.
No global extended-key or mouse options need changing. Without tmux, the existing
direct Codex/Gemini/agy newline mapping is unchanged.

### Source Code Repository

[Xfce4-terminal source code](https://gitlab.xfce.org/apps/xfce4-terminal)

### Download a Release Tarball

[Xfce4-terminal archive](https://archive.xfce.org/src/apps/xfce4-terminal)
    or
[Xfce4-terminal tags](https://gitlab.xfce.org/apps/xfce4-terminal/-/tags)

### Installation

From source code repository: 

    % cd xfce4-terminal
    % meson setup build
    % meson compile -C build
    % meson install -C build

From release tarball:

    % tar xf xfce4-terminal-<version>.tar.xz
    % cd xfce4-terminal-<version>
    % meson setup build
    % meson compile -C build
    % meson install -C build

### Uninstallation

    % ninja uninstall -C build

### Reporting Bugs

Visit the [reporting bugs](https://docs.xfce.org/apps/xfce4-terminal/bugs) page to view currently open bug reports and instructions on reporting new bugs or submitting bugfixes.
