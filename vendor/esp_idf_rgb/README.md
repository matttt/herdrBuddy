# ESP-IDF RGB synchronization backport

These files come from Espressif ESP-IDF **v5.5.2**, matching the pinned Arduino
framework. They retain their Apache-2.0 notices; `LICENSE` is the upstream
license. The component's private helper headers are included so it builds
against the installed SDK without copying a private panel layout into the app.

The original `esp_lcd_panel_rgb.c` SHA-256 is
`d390978ed360cecf1f1e4db91e9b1dbdc0f626d5f14312363946981939b37088`.
The modified file carries a local backport notice and applies
[Espressif commit c0fb05b37e19fafab249d15e98dd161d9a70a593](https://github.com/espressif/esp-idf/commit/c0fb05b37e19fafab249d15e98dd161d9a70a593),
preserved in `backport.patch`. See
[issue 19070](https://github.com/espressif/esp-idf/issues/19070): with automatic
VSYNC restarts enabled, a missed DMA EOF interrupt permanently inverts which
bounce buffer gets refilled. It produces a row shift with stale/flickering
pixels at the start of each bounce block, including on a static image. The fix
resets the software EOF index when restarting DMA and starting transmission.
It bounds this specific desynchronization to one frame; it does not eliminate
all bandwidth starvation or temporary display glitches.

Adapted from the grandmaDexcom 4.3-inch target. We keep its 16 MHz
on-demand VSYNC restart policy and omit the static-frame cache. The
version guard in src/esp_lcd_rgb_driver.c pins this override to 5.5.2.
Check the link map for src/esp_lcd_rgb_driver.c.o and the absence of
libesp_lcd.a(esp_lcd_panel_rgb.c.obj) when updating the framework.
