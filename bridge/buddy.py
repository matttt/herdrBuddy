#!/usr/bin/env python3
"""Herdr Buddy USB bridge. No network listener or Herdr mod required."""

import argparse
import json
import os
from pathlib import Path
import re
import secrets
import shutil
import socket
import subprocess
import sys
import time
import unicodedata

SESSION = os.environ.get("HC_SESSION", "default")
CORE = Path(os.environ.get("XDG_STATE_HOME", Path.home() / ".local/state")) / "herdr-core" / SESSION
APP = Path(os.environ.get("HERDR_APP_HOME", Path.home() / ".config/herdr-app"))
PRIORITY = ("blocked", "done", "working", "idle")
LIMIT = 32
USB_INTERFACES = {
    (0x303A, 0x1001): "ESP32-S3 native USB",
    (0x1A86, 0x55D3): "USB-to-UART",
}
RETRY_DELAY = 30


def command(name, *args):
    installed = Path.home() / ".local/bin" / name
    executable = shutil.which(name) or str(installed)
    return subprocess.run([executable, *args], capture_output=True,
                          check=True, timeout=2).stdout


def terminals():
    # The unframed JSON-RPC method returns titles and timestamps that the
    # short CLI output omits. Fall back to the CLI for custom core locations.
    # https://github.com/herdrdev/herdr-core/blob/master/crates/herdr-core/src/client.rs#L296
    path = os.environ.get("HC_SOCKET", str(CORE / f"{SESSION}.sock"))
    try:
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as conn:
            conn.settimeout(1)
            conn.connect(path)
            conn.sendall(b'{"jsonrpc":"2.0","id":1,"method":"terminal.list","params":{}}\n')
            with conn.makefile("rb") as reader:
                return json.loads(reader.readline())["result"]["terminals"]
    except (OSError, ValueError, KeyError, TypeError):
        return json.loads(command("herdr-core", "ls", "--json"))["terminals"]


def window_state():
    """Use Herdr's optional UI metadata for seen completions and active pane."""
    try:
        view = json.loads((APP / "view.json").read_text())
        tab_id = view["spaces"][view["active"]]
        focus = view["tabs"][tab_id]["focused"]
    except (OSError, ValueError, KeyError, TypeError):
        return None, {}
    attention = view.get("attention") or {}
    try:
        spaces = json.loads((CORE / "docs.json").read_text())["herdr-app"]["value"]["spaces"]
        pending = [t["root"] for s in spaces for t in s["tabs"] if t["id"] == tab_id]
        while pending:
            node = pending.pop()
            if node.get("id") == focus:
                return node["content"]["terminal"], attention
            pending.extend(node.get("children", []))
    except (OSError, ValueError, KeyError, TypeError):
        pass
    return None, attention


def clean(text, length):
    ascii_text = unicodedata.normalize("NFKD", text).encode("ascii", "ignore").decode()
    return " ".join(re.sub(r"[^ -~]", " ", ascii_text).split())[:length]


def age(ms):
    minutes = max(0, ms // 60000)
    if minutes < 1:
        return "<1m"
    if minutes < 60:
        return f"{minutes}m"
    return f"{minutes // 60}h" if minutes < 1440 else f"{minutes // 1440}d"


def agents(items, active, attention, now):
    """Return depth-first families, highest urgency then most recent first."""
    rows, children, updated = {}, {}, {}
    for item in items:
        address = item["address"]
        report = item.get("status") or {}
        if isinstance(report, str):  # herdr-core ls --json
            report = {"state": report, "app": item.get("agent")}
        if not report:
            # As in hc's event_state, secondary records only surface if blocked.
            reports = (item.get("records") or {}).values()
            report = next((r for r in reports if r.get("state") == "blocked"), {})
        state = report.get("state")
        if state == "error":
            state = "blocked"
        if item.get("state") != "live" or state not in PRIORITY:
            continue
        seen = attention.get(address, {})
        if state == "done" and (address == active or (seen.get("word") == "done" and seen.get("seen"))):
            state = "idle"
        app = clean(report.get("app") or "agent", 12).lower()
        if app == "claude-code":
            app = "claude"
        where = (item.get("labels") or {}).get("where") or item.get("where") or ""
        space, _, tab = where.partition(" / ")
        title = item.get("title") or report.get("title") or ""
        title = re.sub(r"^(?:\[ [.!] \] )+", "", clean(title, 64))
        if tab and not tab.isdigit() and tab.lower() not in (app, "claude code"):
            title = tab
        if not title or title.startswith(("/", "~/")):
            title = item.get("name") or tab or address
        updated[address] = item.get("status_ms") or item.get("created_ms") or 0
        rows[address] = dict(space=clean(space, 36), title=clean(title, 64), app=app,
                             state=state, focused=active == address,
                             age=age(now - updated[address]) if updated[address] else "")
        children.setdefault(item.get("parent"), []).append(address)

    visited = set()

    def family(address, depth=0, space=""):
        if address in visited:
            return []
        visited.add(address)
        row = rows[address]
        row["depth"] = min(depth, 3)
        row["space"] = row["space"] or space or clean(address, 36)
        group = [(address, row)]
        for child in children.get(address, ()):
            group.extend(family(child, depth + 1, row["space"]))
        return group

    groups = [family(addr) for parent, addrs in children.items() if parent not in rows
              for addr in addrs]
    groups.sort(key=lambda group: (min(PRIORITY.index(row["state"]) for _, row in group),
                                   -updated[group[0][0]]))
    return [entry for group in groups for entry in group]


def demo():
    examples = [
        ("peak-image-remove", "ClickUp task from shared link", "6m"),
        ("meta", "nh alias in herdr terminal", "35m"),
        ("register relay", "touch-point relay", "57m"),
        ("register claim tppo fix", "TPPro register claim", "57m"),
        ("registers and devices fix", "Workspace sync", "23h"),
        ("small ticket roundup", "ClickUp ticket roundup", "1d"),
        ("registers and devices fix", "Old workflow", "4d"),
        ("registers and devices fix", "Device setup", "4d"),
    ]
    return [(f"t{i + 1}", dict(space=space, title=title, app="claude",
                               state="blocked" if i == 0 else "idle",
                               age=elapsed, depth=0, focused=i == 0))
            for i, (space, title, elapsed) in enumerate(examples)]


class Bridge:
    def __init__(self, simulate=False):
        self.simulate = simulate
        self.ids = {}
        self.next_id = secrets.randbelow(0xFFFFFFFF) + 1
        self.selected = None

    def snapshot(self):
        if self.simulate:
            rows = demo()
        else:
            rows = agents(terminals(), *window_state(), int(time.time() * 1000))
        visible = []
        ids = {}
        for address, row in rows[:LIMIT]:
            if address not in self.ids:
                self.ids[address] = self.next_id
                self.next_id = self.next_id % 0xFFFFFFFF + 1
            ids[address] = self.ids[address]
            if self.simulate and self.selected:
                row["focused"] = self.selected == address
            visible.append(dict(row, id=ids[address]))
        self.ids = ids
        return {"agents": visible, "total": len(rows)}

    def focus(self, token):
        if type(token) is not int:
            return
        address = next((a for a, key in self.ids.items() if key == token), None)
        if address is None:
            return
        if self.simulate:
            self.selected = address
            return
        command("/usr/bin/open", "-b", "dev.herdr.app")
        # Give a newly opened window time to bind its command socket.
        for attempt in range(6):
            try:
                command("herdr-app", "do", "agent.focus", "--terminal", address)
                return
            except subprocess.CalledProcessError:
                if attempt == 5:
                    raise
                time.sleep(0.2)


def encode(data):
    return (json.dumps(data, separators=(",", ":")) + "\n").encode("ascii")


def candidates(ports):
    return {p.device: USB_INTERFACES[p.vid, p.pid] for p in ports
            if (p.vid, p.pid) in USB_INTERFACES}


def serial_port(serial, device):
    # Pyserial opens immediately if passed a path. Configure both reset
    # lines first, and let the context manager open the port on entry.
    port = serial.Serial(port=None, baudrate=115200, timeout=0.05, write_timeout=2, exclusive=True)
    port.dtr = False
    port.rts = False
    port.port = device
    return port


def serve(port, bridge, *, auto=False):
    deadline = time.monotonic() + 12
    connected = False
    next_poll = 0
    incoming = bytearray()
    while True:
        now = time.monotonic()
        if auto and not connected and now >= deadline:
            print(f"No Buddy greeting on {port.port}. Retrying in {RETRY_DELAY}s. "
                  "Specify --port to wait indefinitely.", file=sys.stderr)
            return
        if connected and now >= next_poll:
            try:
                message = bridge.snapshot()
            except (OSError, subprocess.SubprocessError, ValueError, KeyError, TypeError) as exc:
                print(exc, file=sys.stderr)
                bridge.ids.clear()
                message = {"error": "Herdr unavailable"}
            port.write(encode(message))
            next_poll = time.monotonic() + 1

        incoming.extend(port.read_until(b"\n", size=256))
        if not incoming.endswith(b"\n"):
            if len(incoming) > 256:
                incoming.clear()
            continue
        try:
            event = json.loads(incoming)
        except (ValueError, RecursionError):
            continue
        finally:
            incoming.clear()
        if event == {"buddy": 1}:
            if not connected:
                print(f"Herdr Buddy connected on {port.port}", file=sys.stderr, flush=True)
            connected = True
            next_poll = 0
        elif connected and isinstance(event, dict) and "focus" in event:
            try:
                bridge.focus(event["focus"])
                next_poll = 0
            except (OSError, subprocess.SubprocessError) as exc:
                print(exc, file=sys.stderr)
                port.write(encode({"error": "Could not focus agent"}))
                next_poll = time.monotonic() + 2


def run_usb(bridge, serial, list_ports, selected):
    print("Waiting for Herdr Buddy over USB", file=sys.stderr, flush=True)
    retry_at = {}
    while True:
        devices = {selected: "requested port"} if selected else candidates(list_ports.comports())
        # Other boards can share these VID/PIDs. Avoid repeatedly opening
        # an unrecognized device, which can toggle reset on some adapters.
        retry_at = {d: ts for d, ts in retry_at.items() if d in devices}
        for device, interface in devices.items():
            if time.monotonic() < retry_at.get(device, 0):
                continue
            try:
                with serial_port(serial, device) as port:
                    print(f"Listening on {device} ({interface}, 115200 baud) for Buddy greeting",
                          file=sys.stderr, flush=True)
                    serve(port, bridge, auto=not selected)
                    retry_at[device] = time.monotonic() + RETRY_DELAY
            except (OSError, serial.SerialException) as exc:
                print(f"{device} unavailable ({exc})", file=sys.stderr)
                retry_at[device] = time.monotonic() + 3
        time.sleep(1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", help="USB serial device, e.g. /dev/cu.usbmodem101")
    parser.add_argument("--demo", action="store_true", help="Show sample agents and simulate focus")
    parser.add_argument("--check", action="store_true", help="Print one snapshot without USB")
    args = parser.parse_args()
    bridge = Bridge(args.demo)
    if args.check:
        try:
            sys.stdout.buffer.write(encode(bridge.snapshot()))
        except (OSError, subprocess.SubprocessError, ValueError, KeyError, TypeError) as exc:
            parser.error(f"Cannot list Herdr agents ({exc})")
        return

    try:
        import serial
        from serial.tools import list_ports
    except ImportError:
        parser.error("Install pyserial or use ~/.platformio/penv/bin/python3")
    run_usb(bridge, serial, list_ports, args.port)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
