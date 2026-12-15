"""Install or remove the current user's Herdr Buddy LaunchAgent."""
import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import sys

LABEL = "local.herdrbuddy.bridge"
DOMAIN = f"gui/{os.getuid()}"
SERVICE = f"{DOMAIN}/{LABEL}"
LIBRARY = Path.home() / "Library"
APP = LIBRARY / "Application Support" / "Herdr Buddy"
PLIST = LIBRARY / "LaunchAgents" / f"{LABEL}.plist"
LOG = LIBRARY / "Logs" / "Herdr Buddy.log"


def launchctl(*args, check=True):
    return subprocess.run(["/bin/launchctl", *args], check=check,
                          stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)


def stop():
    if launchctl("print", SERVICE, check=False).returncode == 0:
        launchctl("bootout", SERVICE)


def install():
    source = Path(__file__).resolve().parent / "bridge"
    # Test the bundled serial library using the same isolated Python as launchd.
    subprocess.run([sys.executable, "-ESB", "-c",
                    "import serial; from serial.tools import list_ports; list_ports.comports()"],
                   cwd=source, check=True)
    for directory in (APP, PLIST.parent, LOG.parent):
        directory.mkdir(mode=0o700, parents=True, exist_ok=True)
    settings = {
        "Label": LABEL,
        "ProgramArguments": [sys.executable, "-ESBu", str(APP / "bridge" / "buddy.py")],
        "EnvironmentVariables": {
            "PATH": f"{Path.home()}/.local/bin:/opt/homebrew/bin:/usr/local/bin:/usr/bin:/bin",
        },
        "RunAtLoad": True,
        "KeepAlive": True,
        "ThrottleInterval": 10,
        "StandardErrorPath": str(LOG),
    }
    stop()
    shutil.copytree(source, APP / "bridge", dirs_exist_ok=True,
                    ignore=shutil.ignore_patterns("__pycache__", ".DS_Store"))
    temp = PLIST.with_suffix(".tmp")
    temp.write_bytes(plistlib.dumps(settings))
    temp.chmod(0o600)
    temp.replace(PLIST)
    launchctl("enable", SERVICE)
    launchctl("bootstrap", DOMAIN, str(PLIST))
    launchctl("print", SERVICE)
    print("Herdr Buddy is installed. You can close Terminal now.")
    print("It starts automatically at login and waits for the USB cable.")
    print(f"Connection log: {LOG}")


def uninstall():
    stop()
    PLIST.unlink(missing_ok=True)
    # Leave unrelated files in Application Support alone.
    if (APP / "bridge" / "buddy.py").is_file():
        shutil.rmtree(APP / "bridge")
    if APP.is_dir() and not any(APP.iterdir()):
        APP.rmdir()
    LOG.unlink(missing_ok=True)
    print("Herdr Buddy stopped and removed from login. Herdr itself is unchanged.")


if __name__ == "__main__":
    try:
        {"install": install, "uninstall": uninstall}[sys.argv[1]]()
    except subprocess.CalledProcessError as exc:
        sys.exit(exc.stderr or str(exc))
