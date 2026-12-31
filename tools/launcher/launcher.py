#!/usr/bin/env python3
"""Configure, run and analyze ACE simulations from one window.

  python3 tools/launcher/launcher.py              open the launcher
  python3 tools/launcher/launcher.py --browser    use a normal browser tab
  python3 tools/launcher/launcher.py --no-window  only print the address

The first start installs numpy, ruamel.yaml and matplotlib into build/launcher-venv.
"""

import argparse
import importlib.util
import os
import resource
import shutil
import signal
import subprocess
import sys
import threading
import webbrowser
from pathlib import Path

HERE = Path(__file__).resolve().parent
VENV = HERE.parents[1] / "build" / "launcher-venv"
NEEDED = ("numpy", "ruamel.yaml", "matplotlib")
# browsers that can open a page as a plain window, without tabs or an address bar
APP_BROWSERS = ("chromium", "chromium-browser", "google-chrome", "google-chrome-stable", "brave-browser", "microsoft-edge")


def has_packages():
    try:
        return all(importlib.util.find_spec(name) for name in NEEDED)
    except ModuleNotFoundError:
        return False


def use_venv():
    """Restarts in a private environment that has the packages, making it on the first start."""
    python = VENV / "bin" / "python"
    if Path(sys.prefix) != VENV:
        try:
            if not python.exists():
                print(f"first start: setting up {VENV}", flush=True)
                subprocess.run([sys.executable, "-m", "venv", str(VENV)], check=True)
            if subprocess.run([python, "-c", f"import {', '.join(NEEDED)}"], capture_output=True).returncode != 0:
                print(f"installing {', '.join(NEEDED)}", flush=True)
                subprocess.run([python, "-m", "pip", "install", "-q", "--disable-pip-version-check", "-r", str(HERE / "requirements.txt")], check=True)
            os.execv(python, [str(python), *sys.argv])
        except (OSError, subprocess.CalledProcessError) as e:
            print(f"could not set up {VENV}: {e}", file=sys.stderr)
    sys.exit(f"install the packages yourself:  {sys.executable} -m pip install -r {HERE / 'requirements.txt'}")


def open_window(url):
    """Opens the page in its own window if a browser here can do that, else in a tab."""
    for name in APP_BROWSERS:
        if path := shutil.which(name):
            subprocess.Popen([path, f"--app={url}", "--window-size=1500,950"], stdout=subprocess.DEVNULL,
                             stderr=subprocess.DEVNULL, start_new_session=True)
            return
    webbrowser.open(url)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--port", type=int, default=8060)
    parser.add_argument("--browser", action="store_true", help="open in a normal browser tab")
    parser.add_argument("--no-window", action="store_true", help="only print the address")
    args = parser.parse_args()

    if not has_packages():
        use_venv()

    # one sim that flies all samples of a batch keeps a CSV open per rocket
    soft, hard = resource.getrlimit(resource.RLIMIT_NOFILE)
    resource.setrlimit(resource.RLIMIT_NOFILE, (max(soft, min(hard, 10240)), hard))

    from backend import runs, server
    httpd = server.start(args.port)
    url = f"http://127.0.0.1:{httpd.server_port}/"
    print(f"ACE launcher: {url}\nCtrl+C to stop", flush=True)
    if args.browser:
        webbrowser.open(url)
    elif not args.no_window:
        threading.Thread(target=open_window, args=(url,), daemon=True).start()
    # closing the terminal has to stop the sims too
    for s in (signal.SIGTERM, signal.SIGHUP):
        signal.signal(s, lambda *_: sys.exit())
    try:
        httpd.serve_forever()
    except KeyboardInterrupt:
        print()
    finally:
        runs.stop_all()


if __name__ == "__main__":
    main()
