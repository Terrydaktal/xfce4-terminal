"""Run both Meson suites and replay SilkVTE's regressions on Xfce's private library."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile


def require(condition, message):
    if not condition:
        raise SystemExit(message)


def metadata(build, key):
    return json.loads((build / "meson-info" / f"intro-{key}.json").read_text())


def run(build, required, env, prefix):
    tests = {row["name"]: row for row in metadata(build, "tests")}
    require(required <= tests.keys(), f"{build} missing {sorted(required - tests.keys())}")
    subprocess.run(prefix + ["meson", "test", "-C", build, "--no-rebuild", "--print-errorlogs",
                    "--num-processes", "1", "--timeout-multiplier", "2"], env=env, check=True)
    verify_log(build, tests)
    return tests


def verify_log(build, tests):
    log = build / "meson-logs/testlog.json"
    results = [json.loads(line) for line in log.read_text().splitlines()]
    require(len(results) == len(tests), f"Incomplete run in {log}")
    seen = set()
    for case in results:
        name = case["name"].split(":")[-1]
        seen.add(name)
        require(case["result"] == "OK", f"{name} failed or skipped, see {log}")
        check_cases(name, case["stdout"] + "\n" + case.get("stderr", ""))
    require(seen == tests.keys(), f"Unexpected test inventory in {log}")


def check_cases(name, output):
    require(not re.search(r"(?im)^ok .*# skip\b", output), f"{name} skipped a case")
    for contract in INVENTORY["contracts"]:
        if name not in contract["targets"]:
            continue
        for selector in contract["tests"]:
            pattern = (r"^ok [0-9]+ " + re.escape(selector) + r"(?:\s|$)"
                       if selector.startswith("/") else "^" + re.escape(selector) + r" \(")
            require(re.search(pattern, output, re.MULTILINE),
                    f"{name} missing {contract['id']} case {selector}")


INVENTORY = json.loads(Path(__file__).with_name("scroll-contracts.json").read_text())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("vte_build", type=Path)
    parser.add_argument("terminal_build", type=Path)
    args = parser.parse_args()
    vte, terminal = args.vte_build.resolve(), args.terminal_build.resolve()
    legacy = os.environ.get("TEST_TMUX_LEGACY")
    require(legacy and os.access(legacy, os.X_OK), "Set TEST_TMUX_LEGACY to the older tmux executable")
    require(shutil.which("tmux") and not os.path.samefile(legacy, shutil.which("tmux")),
            "Use separate current and legacy tmux executables")
    for build in (vte, terminal):
        subprocess.run(["meson", "compile", "-C", build, "-j", "8"], check=True)
    targets = metadata(terminal, "targets")
    libs = [Path(path) for target in targets for path in target["filename"]
            if Path(path).name.startswith("libvte-2.91.so.")]
    require(len(libs) == 1, "Expected a single private GTK3 VTE build")
    private = libs[0].parent
    with tempfile.TemporaryDirectory(prefix="scroll-check-") as directory:
        env = os.environ.copy()
        for key in ("DISPLAY", "WAYLAND_DISPLAY", "DBUS_SESSION_BUS_ADDRESS", "SESSION_MANAGER",
                    "TMUX", "TMUX_PANE", "LD_LIBRARY_PATH", "LD_PRELOAD", "GDK_BACKEND",
                    "XAUTHORITY", "GDK_SCALE", "GDK_DPI_SCALE", "VTE_SMOOTH_SCROLL",
                    "VTE_SMOOTH_SCROLL_WHEEL", "TEST_TMUX"):
            env.pop(key, None)
        env.update(NO_AT_BRIDGE="1", GIO_USE_VFS="local", TEST_TMUX_LEGACY=str(Path(legacy).resolve()))
        # Keep the real desktop outside every test, even if a case opens a window.
        # Legacy xvfb-run -a checks lock files before launching Xvfb.
        # Simultaneous launches can pick the same number. Prefer atomic
        # allocation and use separate search ranges on older installations.
        options = subprocess.check_output(["xvfb-run", "--help"], text=True)

        def display(number):
            allocation = ["--auto-display"] if "--auto-display" in options else ["-n", str(number), "-a"]
            return ["dbus-run-session", "--", "xvfb-run", *allocation,
                    "-s", "-screen 0 2048x2048x24 -nolisten tcp"]
        cases = {"test-live-scroll-gtk3", "scroll-motion-1x", "scroll-motion-2x"}
        # Each suite owns its display and session bus. The renderer needs
        # no access to the terminal's temporary home or session state.
        renderer_env = env.copy()
        for label, settings in (("xfce", env), ("renderer", renderer_env)):
            for key in ("HOME", "XDG_CONFIG_HOME", "XDG_RUNTIME_DIR", "XDG_CACHE_HOME",
                        "XDG_DATA_HOME", "XDG_STATE_HOME"):
                path = Path(directory, label + "-" + key)
                path.mkdir(mode=0o700)
                settings[key] = str(path)
        with ThreadPoolExecutor(max_workers=2) as pool:
            renderer = pool.submit(run, vte, cases, renderer_env, display(301))
            terminal_suite = pool.submit(run, terminal, set(INVENTORY["test_owners"]) - cases, env, display(201))
            tests = renderer.result()
            terminal_suite.result()
        for case in sorted(cases):
            item = tests[case]
            for scale in (["1", "2"] if case == "test-live-scroll-gtk3" else [item["env"]["GDK_SCALE"]]):
                runtime = dict(renderer_env, **item["env"])
                runtime.update(LD_LIBRARY_PATH=str(private), GDK_SCALE=scale)
                resolved = subprocess.check_output(["ldd", item["cmd"][0]], env=runtime, text=True)
                require(str(private / "libvte-2.91.so") in resolved, "Private renderer not loaded")
                print(f"Testing {private} with {case} at {scale}x", flush=True)
                process = subprocess.run(display(301) + item["cmd"], env=runtime, timeout=120,
                                         text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
                print(process.stdout, flush=True)
                process.check_returncode()
                check_cases(case, process.stdout)
        print("Both suites and all private renderer replays passed.")


if __name__ == "__main__":
    main()
