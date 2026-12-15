"""Build the standalone Mac bridge ZIP with the pySerial macOS modules."""
from pathlib import Path
from zipfile import ZipFile, ZipInfo, ZIP_DEFLATED
import serial

here = Path(__file__).resolve().parent
root = here.parent
target = root / "dist" / "Herdr-Buddy-Mac.zip"
target.parent.mkdir(exist_ok=True)
if serial.VERSION != "3.5":
    raise RuntimeError("Build this bundle with pySerial 3.5")

launcher = '''#!/bin/zsh
set -eu
cd "${0:A:h}"
export PATH="$HOME/.local/bin:/opt/homebrew/bin:/usr/local/bin:$PATH"
for python in python3 "$HOME/.platformio/penv/bin/python3" /usr/bin/python3; do
  if "$python" -ESB -c 'import sys; sys.exit(sys.version_info < (3, 9))' 2>/dev/null; then
    exec "$python" -ESB @ENTRY@
  fi
done
echo 'Install Python 3.9 or newer from https://www.python.org/downloads/macos/ and reopen Herdr Buddy.'
exit 1
'''

with ZipFile(target, "w", compression=ZIP_DEFLATED) as out:
    for name, entry in {
        "Herdr Buddy": 'bridge/buddy.py "$@"',
        "Install at Login": "login.py install",
        "Uninstall": "login.py uninstall",
    }.items():
        info = ZipInfo(f"Herdr Buddy/{name}.command")
        info.external_attr = 0o100755 << 16
        out.writestr(info, launcher.replace("@ENTRY@", entry), compress_type=ZIP_DEFLATED)
    for name in ("login.py", "Read Me.txt"):
        out.write(here / name, f"Herdr Buddy/{name}")
    out.write(here / "pyserial-LICENSE.txt", "Herdr Buddy/bridge/serial/LICENSE.txt")
    for module in ("__init__", "serialposix", "serialutil", "tools/__init__",
                   "tools/list_ports", "tools/list_ports_posix", "tools/list_ports_common",
                   "tools/list_ports_osx"):
        out.write(Path(serial.__file__).parent / f"{module}.py",
                  f"Herdr Buddy/bridge/serial/{module}.py")
    source = (root / "bridge/buddy.py").read_text()
    # Keep the portable demo free of local workspace names.
    start = source.index("    examples = [")
    end = source.index("    return [", start)
    source = source[:start] + '''    examples = [
        ("Website", "Review home page", "6m"),
        ("App", "Run tests", "35m"),
        ("Docs", "Update setup guide", "57m"),
    ]
''' + source[end:]
    out.writestr("Herdr Buddy/bridge/buddy.py", source)
print(target)
