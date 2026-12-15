# Herdr Buddy

A USB companion for Herdr on macOS and the original **Waveshare ESP32-S3-Touch-LCD-4.3**. The screen uses LVGL 9.3 in 480 × 800 portrait. [Link to board](https://www.waveshare.com/esp32-s3-touch-lcd-4.3.htm?srsltid=AY6E963IcwiRPV2adcuisqcbOUxb1uti8Bm0npYs-vl5mjeZ8W26WZJC) You can find a 3d printable case under the `3d-print` folder. I printed at 20% infill with supports with the circular hole facing the build plate. I use a right angle usb cable to plug in the board and route the cable out the back. 

![LVGL display rendered from the eight-agent demo](preview.png)

## Run at login

For an already-flashed Buddy, unzip [Herdr-Buddy-Mac.zip](dist/Herdr-Buddy-Mac.zip) on the Mac running Herdr. Stop any foreground bridge with Control-C and double-click **Install at Login.command** once. Python 3.9+ is required and pySerial is included. Close Terminal after installation.

The per-user LaunchAgent starts immediately, runs at each graphical login and restarts if it exits. It waits for USB and logs connections to `~/Library/Logs/Herdr Buddy.log`. Double-click **Uninstall.command** to stop it and remove the installed files. Run `make mac-zip` to rebuild the portable package.

## Flash and run in Terminal

1. Connect a data cable to either **USB TO UART** or **USB**. Use one connector at a time. Connect only the intended ESP32 for automatic port selection.
2. From this directory, run `make upload && make bridge`. Uploading replaces the board's current firmware. The bridge uses the Python and pyserial already installed with PlatformIO under `~/.platformio`.
3. Start an agent in Herdr. Tap its row to bring Herdr forward and show that agent. The terminal running the bridge needs to stay open.

If upgrading from the original landscape release, stop the old bridge with Control-C, then run the upload and bridge commands again. The landscape firmware only speaks native USB. The portrait build sends its greeting on both connectors and sends taps back over the one that answered. Look for `Listening on …` followed by `Herdr Buddy connected on …`.

For subsequent sessions, double-click **Herdr Buddy.command** or run `make bridge`. The bridge reconnects after unplugging. Use Control-C to stop it before flashing again. To pick a port, run `~/.platformio/penv/bin/platformio device list`, then use the same port for both commands, for example `make upload bridge PORT=/dev/cu.usbmodem101`.

## On the screen

**The backlight is off when nobody needs you.** Tap anywhere to wake Buddy for 15 seconds of inactivity. The first tap only wakes the screen. This also works while disconnected, so you can check the USB status.

When an agent enters **Needs you**, Buddy wakes and fades in the [alert](attention.png) with that agent's space name. Tap **Open** to focus the agent in Herdr, or tap elsewhere to dismiss. After 15 seconds the alert fades back to the list. The backlight stays on while any agent still needs input. A new request takes priority, and simultaneous requests appear in list order.

**Hold the Agents header to turn the screen 180°** if the cable is on the opposite end. The board remembers your choice after a restart. Tap a group heading to collapse or expand that group. Swipe vertically to scroll. The first 32 agents and helpers are shown, sorted by urgency and recency. A helper stays under its parent and can be opened independently. The highlight follows the focused pane when Herdr's local view metadata is available. The firmware uses the built-in Montserrat fonts, so the bridge simplifies titles to printable ASCII.

A single USB cable carries power and serial data. The ESP32 never joins a Wi-Fi network. The bridge looks for the USB-to-UART adapter (1a86:55d3) or native ESP32 USB (303a:1001) and waits for the firmware greeting. It reads [Herdr Core](https://herdr.dev/core/) over the local Unix socket once a second. If that fails it tries `herdr-core ls --json`, which can omit ages and titles. The optional focus and read state come from Herdr's local `view.json` and `docs.json`.

The bridge sends newline-delimited JSON with display labels, status, elapsed time, focus, nesting and temporary numeric IDs. It sends no terminal contents or command arguments. A tap returns only an ID, which the bridge looks up in the latest snapshot before calling `herdr-app do agent.focus --terminal <address>`. It ignores stale IDs. The device clears the list after five seconds without updates.

## Checks

- `./Herdr\ Buddy.command --check` prints a single snapshot from the local Herdr session without touching USB. If this fails, check `~/.local/bin/herdr-core ls --json` and `~/.local/bin/herdr-app ls` in a normal Mac terminal.
- `./Herdr\ Buddy.command --demo` displays sample agents on the connected device. Taps change the demo highlight without switching the Mac's active window.
- `make test` builds the firmware, runs the Python tests, then builds and exercises the same LVGL UI with a simulated pointer. It checks both portrait directions, wake taps, alert timing, and the RGB565 frame buffers. It regenerates `preview.png` and `attention.png`. Desktop tests require CMake, libpng and a C++17 compiler.
- `make package` checks the RGB driver in the linker map and writes `dist/herdr-buddy-4.3.bin`. This is a complete flash image for offset **0x0** on a blank board. Its padding overwrites saved settings in NVS. Use `make upload` for normal firmware updates.

The display driver includes the 16 MHz DMA restart fix adapted from `grandmaDexcom`. See [the driver notes](vendor/esp_idf_rgb/README.md) before changing the pinned framework.
