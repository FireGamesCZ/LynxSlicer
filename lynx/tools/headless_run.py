#!/usr/bin/env python3
"""Run a command on a private headless display, so GUI tests never open windows on the desktop.

    python3 lynx/tools/headless_run.py -- ctest --test-dir build/tests/slic3rutils -C Release
    python3 lynx/tools/headless_run.py -- build/tests/slic3rutils/Release/slic3rutils_tests "[Plugin]"

Starts KWin (`kwin_wayland --virtual`) with XWayland on a session bus of its own, as the MCP harness's
`launch --headless kwin` does (tools/mcp/orca_mcp.py start_headless), runs the command as an X11 client of it
with the desktop's WAYLAND_DISPLAY removed, then stops the compositor. Exits with the command's exit code.
For machines without KWin, use `xvfb-run -a` instead.
"""
import os
import subprocess
import sys
import tempfile

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(REPO, "tools", "mcp"))
import orca_mcp  # noqa: E402


def main(argv):
    if "--" in argv:
        argv = argv[argv.index("--") + 1:]
    if not argv:
        sys.exit(__doc__)
    logdir = tempfile.mkdtemp(prefix="lynx-headless-")
    started = orca_mcp.start_headless("kwin", 1600, 1000, logdir)
    if started is None:
        sys.exit(f"the headless compositor did not start; see {logdir}/mcp-display.log")
    display_env, pid = started
    env = {k: v for k, v in os.environ.items() if k != "WAYLAND_DISPLAY"}
    env.update({k: v for k, v in display_env.items() if k != "WAYLAND_DISPLAY" and v is not None})
    try:
        return subprocess.call(argv, env=env)
    finally:
        orca_mcp.stop_display("kwin", pid, display_env)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
