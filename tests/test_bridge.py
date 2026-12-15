import json
from types import SimpleNamespace
import unittest
from unittest.mock import MagicMock, call, patch

from bridge import buddy


def terminal(address, status, **other):
    return dict(address=address, state="live", status={"state": status, "app": "claude-code"},
                status_ms=60000, **other)


class BridgeTests(unittest.TestCase):
    def test_usb_discovery_and_reset_lines(self):
        ports = [SimpleNamespace(device="uart", vid=0x1a86, pid=0x55d3),
                 SimpleNamespace(device="native", vid=0x303a, pid=0x1001),
                 SimpleNamespace(device="other", vid=0x1a86, pid=0x9999)]
        self.assertEqual(buddy.candidates(ports), {"uart": "USB-to-UART", "native": "ESP32-S3 native USB"})
        serial = MagicMock()
        port = buddy.serial_port(serial, "uart")
        serial.Serial.assert_called_once_with(port=None, baudrate=115200, timeout=0.05,
                                              write_timeout=2, exclusive=True)
        port.open.assert_not_called()
        self.assertIs(port.rts, False)
        self.assertIs(port.dtr, False)
        self.assertEqual(port.port, "uart")

    @patch("sys.stderr")
    @patch.object(buddy.time, "sleep")
    @patch.object(buddy.time, "monotonic")
    @patch.object(buddy, "serve")
    def test_silent_uart_backoff_and_reconnect(self, serve, clock, sleep, _):
        # A firmware upload may leave the UART adapter enumerated throughout.
        now = 0

        def advance(_seconds):
            nonlocal now
            now += 1
            if now > buddy.RETRY_DELAY:
                raise KeyboardInterrupt()

        clock.side_effect = lambda: now
        sleep.side_effect = advance
        serial = MagicMock()
        ports = MagicMock()
        ports.comports.return_value = [SimpleNamespace(device="uart", vid=0x1a86, pid=0x55d3)]
        with self.assertRaises(KeyboardInterrupt):
            buddy.run_usb(buddy.Bridge(), serial, ports, None)
        self.assertEqual(serial.Serial.call_count, 2)
        self.assertEqual(serve.call_count, 2)
        self.assertTrue(serve.call_args.kwargs["auto"])

    @patch("sys.stderr")
    @patch.object(buddy.time, "monotonic")
    def test_slow_uart_greeting_and_explicit_port(self, clock, _):
        for auto, delay in ((True, 7), (False, 90)):
            port = MagicMock()
            port.read_until.side_effect = [b"", buddy.encode({"buddy": 1}), OSError("unplugged")]
            clock.side_effect = [0, 0, delay, delay, delay]
            with self.assertRaisesRegex(OSError, "unplugged"):
                buddy.serve(port, buddy.Bridge(simulate=True), auto=auto)
            port.write.assert_called_once()

    def test_priority_and_independent_helpers(self):
        items = [
            terminal("t1", "working"),
            terminal("t2", "idle", labels={"where": "My project / 1"}, title="Fix tests"),
            terminal("t3", "idle", parent="t2"),
            terminal("t4", "error", parent="t3"),
            terminal("t5", "done"),
            dict(address="t6", state="live", status=None),
            dict(address="t7", state="ended", status={"state": "blocked"}),
        ]
        rows = buddy.agents(items, "t3", {}, 420000)
        self.assertEqual([address for address, row in rows], ["t2", "t3", "t4", "t5", "t1"])
        self.assertEqual([row["depth"] for address, row in rows], [0, 1, 2, 0, 0])
        self.assertEqual(rows[0][1]["title"], "Fix tests")
        self.assertEqual(rows[0][1]["age"], "6m")
        self.assertTrue(rows[1][1]["focused"])
        self.assertEqual(rows[2][1]["space"], "My project")
        self.assertEqual(rows[2][1]["state"], "blocked")

    def test_secondary_blocked_record(self):
        item = dict(address="t8", state="live", status=None,
                    records={"a": {"state": "working"}, "b": {"state": "blocked", "title": "Question"}})
        row = buddy.agents([item], None, {}, 420000)[0][1]
        self.assertEqual(row["title"], "Question")
        self.assertEqual(row["state"], "blocked")

    def test_rpc_and_short_cli(self):
        response = {"result": {"terminals": [terminal("t1", "idle")]}}
        with patch.object(buddy.socket, "socket") as sock:
            conn = sock.return_value.__enter__.return_value
            reader = conn.makefile.return_value.__enter__.return_value
            reader.readline.return_value = buddy.encode(response)
            self.assertEqual(buddy.terminals(), response["result"]["terminals"])
            self.assertEqual(json.loads(conn.sendall.call_args.args[0])["method"], "terminal.list")
        short = dict(state="live", status="done", address="t1", agent="codex", where="meta / Notes")
        with patch.object(buddy.socket, "socket", side_effect=OSError), \
                patch.object(buddy, "command", return_value=buddy.encode({"terminals": [short]})):
            seen = {"t1": {"word": "done", "seen": True}}
            row = buddy.agents(buddy.terminals(), None, seen, 420000)[0][1]
            self.assertEqual(row["state"], "idle")
            self.assertEqual(row["title"], "Notes")
            self.assertEqual(row["app"], "codex")

    @patch.object(buddy, "window_state", return_value=(None, {}))
    @patch.object(buddy, "terminals")
    @patch.object(buddy, "command")
    def test_focus_by_address_survives_reorder_and_rejects_stale_taps(self, cmd, listing, _):
        bridge = buddy.Bridge()
        listing.return_value = [terminal("t1", "idle"), terminal("box/t2", "working")]
        token = bridge.snapshot()["agents"][0]["id"]
        listing.return_value[0]["status"]["state"] = "blocked"
        self.assertEqual(bridge.snapshot()["agents"][1]["id"], token)
        bridge.focus(token)
        self.assertEqual(cmd.call_args_list, [
            call("/usr/bin/open", "-b", "dev.herdr.app"),
            call("herdr-app", "do", "agent.focus", "--terminal", "box/t2"),
        ])
        listing.return_value.pop()
        bridge.snapshot()
        for bad in (token, "t1", False, None, -1, ["t1"]):
            bridge.focus(bad)
        self.assertEqual(cmd.call_count, 2)

    @patch.object(buddy, "window_state", return_value=(None, {}))
    @patch.object(buddy, "terminals")
    def test_frame_bounds_clean_text_and_private_fields(self, listing, _):
        text = "Café\n" + '"' * 120
        listing.return_value = [terminal(f"t{i}", "working", title=text, labels={"where": text},
                                         argv=["PRIVATE"], cwd="/PRIVATE") for i in range(40)]
        message = buddy.Bridge().snapshot()
        self.assertEqual(message["total"], 40)
        self.assertEqual(len(message["agents"]), 32)
        self.assertTrue(message["agents"][0]["title"].startswith("Cafe "))
        wire = buddy.encode(message)
        self.assertLess(len(wire), 12 * 1024)
        self.assertNotIn(b"PRIVATE", wire)
        self.assertEqual(wire.count(b"\n"), 1)

    def test_serial_handshake_and_demo_tap(self):
        bridge = buddy.Bridge(simulate=True)
        port = MagicMock()
        port.port = "test USB"

        def events():
            yield b"ESP-ROM\n"
            yield b'{"focus":4}\n'
            yield b'{"bud'
            port.write.assert_not_called()
            yield b'dy":1}\n'
            first = json.loads(port.write.call_args.args[0])
            self.assertEqual(first["total"], 8)
            yield buddy.encode({"focus": first["agents"][3]["id"]})
            second = json.loads(port.write.call_args.args[0])
            self.assertTrue(second["agents"][3]["focused"])
            self.assertFalse(second["agents"][0]["focused"])
            raise OSError("unplugged")

        port.read_until.side_effect = events()
        with patch.object(buddy, "command") as cmd, patch("sys.stderr") as log, \
                self.assertRaisesRegex(OSError, "unplugged"):
            buddy.serve(port, bridge)
        cmd.assert_not_called()
        log.write.assert_any_call("Herdr Buddy connected on test USB")


if __name__ == "__main__":
    unittest.main()
