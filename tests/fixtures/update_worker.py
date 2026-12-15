#!/usr/bin/python3
"""Mock systemd-run/update worker for a private-bus GTK test only."""
import json
import os
from pathlib import Path
import sys

import gi
gi.require_version("Gio", "2.0")
from gi.repository import Gio, GLib

mode = int(os.environ["TERMINAL_UPDATE_TEST_SCENARIO"])
if mode == 11:
    sys.exit(1)
request = json.loads(sys.argv[sys.argv.index("--serve") + 1])
state_file = Path(os.environ["TERMINAL_UPDATE_TEST_DIRECTORY"]) / "worker.json"
counts = {"begins": 0, "reports": 0, "starts": 0, "cancelled_before_retry": 0}
scope = "0" * 64
if mode >= 20 and state_file.exists():
    counts = json.loads(state_file.read_text())
    assert counts["cancelled_before_retry"] == 1 and counts["starts"] == 0
    assert request["expected_scope"] == scope
    assert request["job_id"] != counts["cancelled_job"]
    assert request["window_uuid"] == counts["window_uuid"]
counts["begins"] += 1
rebuild = mode >= 20 and (counts["begins"] == 1 or mode == 21)
phase = "preparing" if mode == 9 else "failed" if mode == 7 else "ready"
loop = GLib.MainLoop()
bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
xml = """<node><interface name='org.xfce.Terminal.Update1'>
<method name='GetStatus'><arg type='s' direction='out'/></method>
<method name='Confirm'><arg type='b' direction='in'/><arg type='s' direction='out'/></method>
<method name='Cancel'><arg type='s' direction='out'/></method>
</interface></node>"""


def persist():
    temporary = state_file.with_suffix(".tmp")
    temporary.write_text(json.dumps(counts))
    temporary.replace(state_file)


def method(connection, sender, path, interface, name, parameters, invocation):
    global phase, rebuild
    if name == "GetStatus":
        counts["reports"] += 1
        if mode == 8 and counts["reports"] == 1:
            # Retarget after preparation but before the client authorizes execution.
            launch = Path(request["launch_path"])
            launch.unlink()
            launch.symlink_to("/usr/bin/true")
        if rebuild:
            # Publish identical ELF bytes at the same path, but with a new inode.
            launch = Path(request["executable"])
            replacement = launch.with_suffix(".new")
            replacement.write_bytes(launch.read_bytes())
            replacement.chmod(0o700)
            replacement.replace(launch)
            rebuild = False
    elif name == "Confirm":
        counts["starts"] += 1
        phase = "failed" if mode in (12, 13) else "complete"
    elif name == "Cancel":
        if mode in (20, 21, 22) and counts["begins"] == 1:
            counts.update(cancelled_before_retry=1, cancelled_job=request["job_id"],
                          window_uuid=request["window_uuid"])
        GLib.timeout_add(25, lambda: (loop.quit(), False)[1])
    persist()
    report = {"operation_id": "other" if mode == 5 else request["job_id"],
              "window_uuid": "other" if mode == 3 else request["window_uuid"],
              "owner_pid": request["owner_pid"] + (1 if mode == 4 else 0),
              "phase": phase, "message": "Isolated terminal-owned update fixture",
              "preserves_processes": mode not in (1, 2, 8, 10, 16, 17, 18, 19)}
    if mode >= 20:
        report["preview_scope"] = "1" * 64 if mode == 22 and counts["begins"] == 2 else scope
        if name == "Cancel":
            report["preview_cancelled"] = mode != 23 and phase == "ready"
    if mode == 1:
        report["confirmation_kind"] = "fish-shell"
    invocation.return_value(GLib.Variant("(s)", ("broken" if mode == 6 else json.dumps(report),)))


node = Gio.DBusNodeInfo.new_for_xml(xml)
bus.register_object("/org/xfce/Terminal/Update", node.interfaces[0], method, None, None)
bus.call_sync("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
              "RequestName", GLib.Variant("(su)", (request["service"], 4)), None, 0, 1000, None)
persist()
GLib.timeout_add_seconds(20, lambda: (loop.quit(), False)[1])
loop.run()
