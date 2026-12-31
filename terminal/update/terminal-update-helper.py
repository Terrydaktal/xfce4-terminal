#!/usr/bin/python3
"""Private, on-demand XFCE Terminal update worker. Not a desktop tracking daemon."""

import json
import os
from pathlib import Path
import re
import secrets
import sys
import tempfile
import threading
import time
import uuid
from xml.etree import ElementTree

from core import Replacement, gate
from processes import UpdateError, identity

PATH = "/org/xfce/Terminal/Update"
INTERFACE = "org.xfce.Terminal.Update1"
TERMINAL_PATH = "/org/xfce/Terminal"
TERMINAL_INTERFACE = "org.xfce.Terminal5"
LAUNCHER = "com.terrydaktal.ApplicationLauncher"
PROGRAMS = ("codex", "fish", "pi", "agy", "opsec-pi")
XML = """<node><interface name='org.xfce.Terminal.Update1'>
<method name='GetStatus'><arg type='s' direction='out'/></method>
<method name='Confirm'><arg type='b' direction='in'/><arg type='s' direction='out'/></method>
<method name='Cancel'><arg type='s' direction='out'/></method>
<method name='KWinResult'><arg type='s' direction='in'/><arg type='s' direction='in'/></method>
<method name='Operate'><arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='s' direction='out'/></method>
</interface></node>"""


def unpack(value):
    if hasattr(value, "unpack"):
        return unpack(value.unpack())
    if isinstance(value, dict):
        return {key: unpack(item) for key, item in value.items()}
    if isinstance(value, (tuple, list)):
        return [unpack(item) for item in value]
    return value


class Backend:
    placement_path = None

    def __init__(self, request):
        import gi
        gi.require_version("Gio", "2.0")
        from gi.repository import Gio, GLib
        self.Gio, self.GLib = Gio, GLib
        self.request = request
        self.connection = Gio.bus_get_sync(Gio.BusType.SESSION, None)
        self.lock = threading.Lock()
        self.confirmed = threading.Event()
        self.cancelled = threading.Event()
        self.pending = {}
        self.token = secrets.token_hex(32)
        self.coordinator_owner = None
        self.operations = threading.Lock()
        self.replacement = Replacement(request, self, __file__)
        self.status = {"phase": "preparing", "operation_id": request["job_id"],
                       "window_uuid": request["window_uuid"], "owner_pid": request["owner_pid"]}
        self.directory = tempfile.TemporaryDirectory(prefix="xfce-update-kwin-", dir=os.environ.get("XDG_RUNTIME_DIR"))
        owner = self.dbus("GetConnectionUnixProcessID", "(s)", [request["owner_bus"]])[0]
        user = self.dbus("GetConnectionUnixUser", "(s)", [request["owner_bus"]])[0]
        if owner != request["owner_pid"] or user != os.getuid():
            raise UpdateError("The update request does not belong to its terminal process")
        self.kwin_owner = self.dbus("GetNameOwner", "(s)", ["org.kde.KWin"])[0]
        node = Gio.DBusNodeInfo.new_for_xml(XML)
        self.registration = self.connection.register_object(PATH, node.interfaces[0], self.method, None, None)
        result = self.dbus("RequestName", "(su)", [request["service"], 4])[0]
        if result != 1:
            raise UpdateError("The private update service name is already in use")

    def call(self, service, path, interface, method, signature="()", values=(), timeout=3000):
        result = self.connection.call_sync(service, path, interface, method,
            self.GLib.Variant(signature, tuple(values)), None,
            self.Gio.DBusCallFlags.NO_AUTO_START, timeout, None)
        return unpack(result)

    def dbus(self, method, signature="()", values=()):
        return self.call("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                         method, signature, values)

    def method(self, connection, sender, path, interface, method, parameters, invocation):
        try:
            values = parameters.unpack()
            if method == "KWinResult":
                if sender != self.kwin_owner or len(values[1]) > 65536:
                    raise UpdateError("Untrusted KWin placement reply")
                with self.lock:
                    pending = self.pending.get(values[0])
                    if pending:
                        pending[1].update(json.loads(values[1]))
                        pending[0].set()
                invocation.return_value(None)
                return
            if method == "Operate":
                token, action, payload = values
                if (not secrets.compare_digest(token, self.token) or len(payload) > 2 * 1024 * 1024
                        or (self.coordinator_owner is not None and sender != self.coordinator_owner)):
                    raise UpdateError("Untrusted lifecycle operation")
                if self.dbus("GetConnectionUnixUser", "(s)", [sender])[0] != os.getuid():
                    raise UpdateError("The lifecycle worker belongs to another user")
                self.coordinator_owner = sender
                def execute():
                    try:
                        with self.operations:
                            operation = json.loads(payload)
                            self.placement_path = operation.pop("placement_path", None)
                            try:
                                result = self.operate(action, operation)
                            finally:
                                self.placement_path = None
                        reply = dict(ok=result)
                    except Exception as error:
                        reply = dict(error=str(error))
                    invocation.return_value(self.GLib.Variant("(s)", (json.dumps(reply),)))
                threading.Thread(target=execute, name="terminal-staging-operation", daemon=True).start()
                return
            if method != "GetStatus" and sender != self.request["owner_bus"]:
                raise UpdateError("Only the requesting terminal can confirm or cancel this update")
            if method == "Confirm":
                if self.status["phase"] != "ready" or self.cancelled.is_set():
                    raise UpdateError("The update is not awaiting confirmation")
                if values[0]:
                    self.confirmed.set()
                else:
                    self.cancelled.set()
            elif method == "Cancel":
                if self.status["phase"] in ("preparing", "ready"):
                    self.cancelled.set()
            elif method != "GetStatus":
                raise UpdateError("Unknown update method")
            with self.lock:
                report = self.status.copy()
            if method == "Cancel":
                report["preview_cancelled"] = not self.confirmed.is_set() and self.cancelled.is_set()
            payload = json.dumps(report)
            invocation.return_value(self.GLib.Variant("(s)", (payload,)))
        except Exception as error:
            invocation.return_dbus_error("org.xfce.Terminal.Update1.Refused", str(error))

    def operate(self, action, value):
        if action == "Publish":
            if value.get("phase") not in ("preparing", "ready", "running", "closing", "complete", "failed"):
                raise UpdateError("Unknown lifecycle phase")
            if value["phase"] == "ready":
                value = dict(value, preview_scope=self.replacement.preview_scope())
            self.publish(value)
            return {}
        if action == "AwaitConfirmation":
            self.wait_for_confirmation(300)
            return {}
        if action == "Capture": return self.replacement.capture()
        if action == "Preflight": return self.replacement.preflight()
        if action == "Stage": return self.replacement.stage(value)
        if action == "Hold":
            self.hold_original(True)
            return {}
        if action == "Release": return self.replacement.release()
        if action == "Records": return self.replacement.records()
        if action == "Commit": return self.replacement.commit()
        if action == "Discard" and self.cancelled.is_set() and not self.confirmed.is_set():
            return dict(original_closed=False)  # A cancelled preview never acquired a hold.
        if action in ("Discard", "Recover"):
            return self.replacement.recover(preserve_original=action == "Recover")
        raise UpdateError("Unknown generic terminal operation")

    def publish(self, status):
        with self.lock:
            self.status = {"operation_id": self.request["job_id"],
                           "window_uuid": self.request["window_uuid"],
                           "owner_pid": self.request["owner_pid"], **status}
            payload = json.dumps(self.status)
        try:
            self.save_status(payload)
        except (OSError, UpdateError) as error:
            # Status persistence is secondary; mandatory recovery is saved by the
            # transaction itself before closing any original window.
            print(f"Could not persist terminal update status: {error}", file=sys.stderr, flush=True)
        if status["phase"] == "failed":
            print(payload, file=sys.stderr, flush=True)

    def coordinator_lost(self):
        # Publish/Commit may have finished while the observer was sleeping or
        # checking the bus owner. Never overwrite a final outcome after success.
        with self.operations:
            if self.status["phase"] in ("complete", "failed"):
                return
            try:
                self.replacement.recover()
            except Exception:
                pass
            self.publish(dict(self.status, phase="failed", original_closed=self.replacement.closed,
                message="The lifecycle worker stopped. The original window and recovery records were retained when possible; no automatic restart was attempted."))

    def save_status(self, payload):
        directory = Path(os.environ.get("XDG_STATE_HOME", str(Path.home() / ".local/state"))) / "xfce4-terminal/updates"
        directory.mkdir(mode=0o700, parents=True, exist_ok=True)
        if directory.is_symlink() or directory.stat().st_uid != os.getuid():
            raise UpdateError("The terminal update status directory is not private")
        temporary = directory / (self.request["job_id"] + ".status.tmp")
        descriptor = os.open(temporary, os.O_WRONLY | os.O_CREAT | os.O_TRUNC | os.O_NOFOLLOW, 0o600)
        with os.fdopen(descriptor, "w") as stream:
            stream.write(payload)
        temporary.replace(directory / (self.request["job_id"] + ".status.json"))

    def check_cancelled(self):
        if self.cancelled.is_set():
            raise UpdateError("Update cancelled; original left untouched")

    def wait_for_confirmation(self, seconds):
        deadline = time.monotonic() + seconds
        while not self.confirmed.wait(0.1):
            self.check_cancelled()
            if time.monotonic() >= deadline:
                raise UpdateError("Update confirmation expired; original left untouched")
            if not self.dbus("NameHasOwner", "(s)", [self.request["owner_bus"]])[0]:
                raise UpdateError("The requesting terminal closed before confirmation")

    def records(self, owner):
        try:
            return self.call(owner, TERMINAL_PATH, TERMINAL_INTERFACE, "ListTerminals")[0]
        except Exception as error:
            raise UpdateError(f"Terminal control API is unavailable: {error}") from error

    def terminal_owner(self, pid):
        owners = set()
        for name in self.dbus("ListNames")[0]:
            if not (name == "org.xfce.Terminal5" or name.startswith("org.xfce.Terminal5.Instance.")):
                continue
            try:
                if self.dbus("GetConnectionUnixProcessID", "(s)", [name])[0] == pid:
                    owners.add(self.dbus("GetNameOwner", "(s)", [name])[0])
            except Exception:
                continue
        if len(owners) != 1:
            raise UpdateError(f"Expected one control API for replacement PID {pid}; found {len(owners)}")
        return owners.pop()

    def kwin_script_nodes(self):
        xml = self.call(self.kwin_owner, "/Scripting", "org.freedesktop.DBus.Introspectable",
                        "Introspect")[0]
        return {node.get("name") for node in ElementTree.fromstring(xml).findall("node")}

    def kwin(self, action, **values):
        # A cooperating coordinator owns one script across capture, stage
        # and commit. Older launchers and coordinator-loss recovery use ours.
        if self.placement_path:
            reply = self.call(self.coordinator_owner, self.placement_path,
                "com.terrydaktal.ApplicationLauncher.Placement1", "Place", "(s)",
                [json.dumps(dict(action=action, **values))], timeout=12000)
            result = json.loads(reply[0])
            if "error" in result:
                raise UpdateError(result["error"])
            return result["ok"]
        nonce = uuid.uuid4().hex
        event, response = threading.Event(), {}
        request = {"service": self.connection.get_unique_name(), "path": PATH,
                   "nonce": nonce, "action": action, **values}
        script = Path(self.directory.name) / f"{nonce}.js"
        loaded = []
        with self.lock:
            self.pending[nonce] = (event, response)
        try:
            script.write_text("var request = " + json.dumps(request) + ";\n" +
                              Path(__file__).with_name("kwin.js").read_text())
            # KWin can assign IDs by script count even when there are holes.
            # Keep collisions loaded but unstarted so the next ID can advance.
            occupied = self.kwin_script_nodes()
            for attempt in range(16):
                name = f"xfce-terminal-update-{nonce}-{attempt}"
                script_id = self.call(self.kwin_owner, "/Scripting", "org.kde.kwin.Scripting", "loadScript",
                                      "(ss)", [str(script), name])[0]
                if script_id < 0:
                    raise UpdateError("KWin refused the terminal placement helper")
                loaded.append(name)
                node = f"Script{script_id}"
                registered = self.kwin_script_nodes()
                if node in registered and node not in occupied:
                    break
                occupied = registered
            else:
                raise UpdateError("KWin could not allocate a free script ID for the terminal placement helper")
            self.call(self.kwin_owner, f"/Scripting/{node}", "org.kde.kwin.Script", "run")
            if not event.wait(3):
                raise UpdateError(f"KWin did not answer the {action} request")
            if "error" in response:
                raise UpdateError(response["error"])
            if not isinstance(response.get("ok"), dict):
                raise UpdateError("KWin returned invalid window metadata")
            return response["ok"]
        except self.GLib.Error as error:
            raise UpdateError(f"KWin {action} failed: {error.message}") from error
        finally:
            for name in reversed(loaded):
                try:
                    self.call(self.kwin_owner, "/Scripting", "org.kde.kwin.Scripting", "unloadScript", "(s)", [name])
                except self.GLib.Error:
                    pass
            script.unlink(missing_ok=True)
            with self.lock:
                self.pending.pop(nonce, None)

    def close_original(self, window_uuid):
        self.call(self.request["owner_bus"], TERMINAL_PATH, TERMINAL_INTERFACE, "CloseForUpdate",
                  "(ss)", [window_uuid, self.request["service"]])

    def hold_original(self, enabled):
        self.call(self.request["owner_bus"], TERMINAL_PATH, TERMINAL_INTERFACE, "HoldForUpdate",
                  "(ssb)", [self.request["window_uuid"], self.request["service"], enabled])

    def finish_replacement(self, owner):
        self.call(owner, TERMINAL_PATH, TERMINAL_INTERFACE, "FinishUpdate",
                  "(s)", [self.request["service"]])


def fish_config_changed(backend, owner, process, executable):
    """Allow a same-image reload only for this Fish instance's verified config change."""
    image = os.stat(f"/proc/{process['pid']}/exe")
    target = dict(pid=process["pid"], start_time=process["start_ticks"],
                  image_dev=image.st_dev, image_ino=image.st_ino, launch_path=executable)
    deadline = time.monotonic() + 2
    while True:
        backend.check_cancelled()
        raw = backend.call(owner, "/Freshness", LAUNCHER + ".Freshness1", "GetProcessStatus",
                           "(uttts)", tuple(target.values()), timeout=2000)[0]
        if len(raw) > 16384:
            return False
        report = json.loads(raw)
        if report.get("schema_version") != 1 or report.get("target") != target:
            return False
        if report.get("status") != "unknown" or report.get("reason") != "Inspection pending":
            return (report.get("status") == "current" and report.get("fish_config_changed") is True
                    and all(report.get(key) == target[key] for key in ("start_time", "image_dev", "image_ino")))
        if time.monotonic() >= deadline:
            return False
        time.sleep(0.05)


def update_program(backend):
    """Use the daemon's exact-process preview; this path never replaces a window."""
    request = backend.request
    process = request["process"]

    def require_active_tab():
        records = backend.records(request["owner_bus"])
        active = [row for row in records if row["window_uuid"] == request["window_uuid"] and row["active"]]
        if (len(active) != 1 or active[0]["tab_uuid"] != request["tab_uuid"]
                or not active[0].get("input_enabled", True)):
            raise UpdateError("The target tab changed or is no longer accepting input")
        if identity(process["pid"])["start"] != process["start_ticks"]:
            raise UpdateError("The active application process changed")

    require_active_tab()
    window = backend.kwin("capture", pid=request["owner_pid"], title=request["window_title"])["id"]
    owner = backend.dbus("GetNameOwner", "(s)", [LAUNCHER])[0]

    def tracker(method, signature, *values):
        raw = backend.call(owner, "/Tracker", LAUNCHER + ".Tracker1", method, signature, values)[0]
        if len(raw) > 65536:
            raise UpdateError("Oversized application update reply")
        result = json.loads(raw)
        if "Err" in result:
            raise UpdateError(result["Err"])
        return result["Ok"]

    job = tracker("BeginProcessUpdatePreview", "(sits)", window, process["pid"],
                  process["start_ticks"], process["application"])
    # The tracker supplies its own opaque operation ID, not a terminal UUID.
    if not isinstance(job, str) or not job or len(job) > 128:
        raise UpdateError("The application updater returned an invalid operation ID")

    def wait_report(waiting, timeout):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            backend.check_cancelled()
            report = tracker("GetApplicationUpdateReport", "(s)", job)
            if report.get("operation_id") != job or report.get("window_id") != window:
                raise UpdateError("The application updater returned a mismatched operation")
            if report["phase"] == "failed":
                raise UpdateError(report["message"])
            if report["phase"] not in waiting:
                return report
            time.sleep(0.2)
        raise UpdateError("Timed out waiting for the application updater; no automatic retry was attempted")

    report = wait_report(("preparing",), 85)
    actions = [action for action in report["actions"] if action["id"] == "program"]
    if report["phase"] != "ready" or len(actions) != 1:
        raise UpdateError("No exact application update was prepared")
    action = actions[0]
    if not action["eligible"]:
        raise UpdateError(action["message"])
    if action["program"]["identity"] != process:
        raise UpdateError("The application updater selected a different process")

    def require_restart_reason():
        # Pi's executable in the plan is a launcher, not the observed client image.
        if process["application"] not in ("pi", "opsec-pi") and os.path.samefile(
                action["program"]["executable"], f"/proc/{process['pid']}/exe"):
            if process["application"] == "fish" and fish_config_changed(
                    backend, owner, process, action["program"]["executable"]):
                return
            raise UpdateError("The active application already runs the selected build")

    require_restart_reason()
    if action.get("activity_warning"):
        raise UpdateError("Codex is busy or its activity could not be verified. "
                          "Retry when Codex is idle; nothing was restarted.")
    backend.publish(dict(phase="ready", preserves_processes=False, message=action["message"]))
    backend.wait_for_confirmation(300)
    backend.check_cancelled()
    require_active_tab()
    require_restart_reason()
    tracker("StartApplicationUpdate", "(ssb)", job, "program", True)
    backend.publish(dict(phase="running", message="Restarting the active application"))
    report = wait_report(("ready", "running"), 285)
    if report["phase"] != "complete":
        raise UpdateError("Unexpected application update outcome")
    backend.publish(dict(phase="complete", message=report["message"]))


def serve(request):
    required = ("owner_bus", "owner_pid", "window_uuid", "window_title", "job_id", "service")
    if not isinstance(request, dict) or any(key not in request for key in required):
        raise UpdateError("Incomplete terminal update request")
    uuid.UUID(request["window_uuid"])
    uuid.UUID(request["job_id"])
    expected = "org.xfce.Terminal5.Update.i" + request["job_id"].replace("-", "_")
    process = request.get("process")
    if request["service"] != expected:
        raise UpdateError("Invalid terminal update service or launch metadata")
    if "expected_scope" in request and (process is not None
            or not isinstance(request["expected_scope"], str)
            or not re.fullmatch(r"[0-9a-f]{64}", request["expected_scope"])):
        raise UpdateError("Invalid terminal update retry scope")
    if process is None:
        if ("executable" not in request or "launch_path" not in request
                or request.get("launch_kind") not in ("executable", "repo-wrapper")):
            raise UpdateError("Invalid terminal launch metadata")
        if (vte := request.get("private_vte")) is not None:
            if (not isinstance(vte, dict) or not isinstance(vte.get("path"), str)
                    or not os.path.isabs(vte["path"]) or len(vte["path"]) > 4096
                    or os.path.basename(vte["path"]) != "libvte-2.91.so.0"
                    or not isinstance(vte.get("stamp"), list) or len(vte["stamp"]) != 5
                    or any(type(value) is not int for value in vte["stamp"])
                    or type(vte.get("changed")) is not bool):
                raise UpdateError("Invalid private VTE launch metadata")
    else:
        uuid.UUID(request["tab_uuid"])
        if (not isinstance(process, dict) or process.get("application") not in PROGRAMS
                or type(process.get("pid")) is not int or not 1 < process["pid"] < 2**31
                or type(process.get("start_ticks")) is not int or not 0 < process["start_ticks"] < 2**64):
            raise UpdateError("Invalid single-program update target")
    identity(request["owner_pid"])
    backend = Backend(request)
    loop = backend.GLib.MainLoop()
    backend.connection.connect("closed", lambda *arguments: (backend.cancelled.set(), loop.quit()))

    def work():
        if process is not None:
            try:
                update_program(backend)
            except Exception as error:
                backend.publish(dict(phase="failed", message=str(error)))
            backend.GLib.timeout_add_seconds(60, lambda: (loop.quit(), False)[1])
            return
        try:
            value = dict(request, protocol=1, token=backend.token, placement_protocol=1)
            job_id = backend.call("com.terrydaktal.ApplicationLauncher", "/Lifecycle",
                "com.terrydaktal.ApplicationLauncher.Lifecycle1", "BeginWindowUpdate", "(s)",
                [json.dumps(value)], timeout=12000)[0]
        except Exception as error:
            backend.publish(dict(phase="failed", original_closed=False,
                message=f"Lifecycle backend unavailable: {error}. Start or update applicationlauncherd; no original window was closed."))
            return
        while backend.status["phase"] not in ("failed", "complete"):
            time.sleep(0.2)
            if backend.status["phase"] in ("failed", "complete"):
                break
            if backend.coordinator_owner is None:
                try:
                    report = json.loads(backend.call("com.terrydaktal.ApplicationLauncher", "/Lifecycle",
                        "com.terrydaktal.ApplicationLauncher.Lifecycle1", "GetWindowUpdateReport", "(s)", [job_id])[0])
                    if report.get("phase") == "failed":
                        backend.publish(dict(report, original_closed=False))
                        break
                except Exception:
                    pass
            if backend.coordinator_owner is not None and not backend.dbus("NameHasOwner", "(s)", [backend.coordinator_owner])[0]:
                backend.coordinator_lost()
                break
        if backend.status["phase"] == "failed" and backend.status.get("original_closed"):
            def show_failure():
                import gi
                gi.require_version("Gtk", "3.0")
                from gi.repository import Gtk
                if not Gtk.init_check()[0]:
                    return False
                dialog = Gtk.MessageDialog(message_type=Gtk.MessageType.ERROR, buttons=Gtk.ButtonsType.CLOSE,
                                           text="Update Terminal")
                dialog.set_title("Update Terminal")
                dialog.format_secondary_text(backend.status["message"] + "\n\nRecovery commands: " +
                                             str(backend.status.get("backup", "unavailable")))
                dialog.connect("response", lambda widget, response: (widget.destroy(), loop.quit()))
                dialog.show_all()
                return False
            backend.GLib.idle_add(show_failure)
            backend.GLib.timeout_add_seconds(300, lambda: (loop.quit(), False)[1])
        else:
            backend.GLib.timeout_add_seconds(60, lambda: (loop.quit(), False)[1])

    threading.Thread(target=work, name="terminal-update", daemon=True).start()
    loop.run()
    backend.replacement.cleanup()
    backend.directory.cleanup()


def main(arguments):
    if len(arguments) >= 4 and arguments[0] == "--gate":
        index, options = 2, {}
        while index < len(arguments) and arguments[index] != "--":
            option = arguments[index]
            if option not in ("--title", "--environment", "--executable") or option in options or index + 1 >= len(arguments):
                raise UpdateError("Invalid prepared startup gate options")
            options[option] = arguments[index + 1]
            index += 2
        if index >= len(arguments) - 1:
            raise UpdateError("The prepared startup command is missing")
        return gate(arguments[1], arguments[index + 1:], title=options.get("--title"),
                    environment=json.loads(options["--environment"]) if "--environment" in options else None,
                    executable=options.get("--executable"))
    if len(arguments) == 2 and arguments[0] == "--serve" and len(arguments[1]) <= 65536:
        serve(json.loads(arguments[1]))
        return 0
    raise UpdateError("This private helper must be started by xfce4-terminal")


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv[1:]))
    except Exception as error:
        print(f"xfce4-terminal update: {error}", file=sys.stderr)
        sys.exit(1)
