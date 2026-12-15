// Waveshare ESP32-S3-Touch-LCD-4.3. Timing, pins, touch and frame fence
// adapted from grandmaDexcom/src/waveshare_rgb.cpp.
#include "panel.h"
#include "portrait.h"
#include <Preferences.h>
#include "touch_input.h"
#include <Arduino.h>
#include <lvgl.h>
#include <Wire.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_rgb.h>
#include <atomic>

namespace {
Portrait portrait;
Preferences settings;
void *front, *back;
constexpr uint32_t kPixelClockHz = 16000000;
constexpr int kBounceBufferLines = 10;
constexpr uint8_t kExpanderModeAddress = 0x24;
constexpr uint8_t kExpanderOutputAddress = 0x38;
constexpr uint8_t kTouchAddress = 0x5D;
constexpr int kTouchInterrupt = 4;
// Keep SD deselected, USB selected, LCD/touch out of reset, backlight off.
uint8_t expanderOutputs = 0x1A;
constexpr uint8_t kBacklightPin = 2;
bool frameReady = false;
bool backlightRequested = true;

bool writeExpander(uint8_t address, uint8_t value) {
  Wire.beginTransmission(address);
  Wire.write(value);
  return Wire.endTransmission() == 0;
}

bool setExpanderPin(uint8_t pin, bool high) {
  const uint8_t next = high ? expanderOutputs | (1U << pin)
                            : expanderOutputs & ~(1U << pin);
  if (!writeExpander(kExpanderOutputAddress, next)) return false;
  expanderOutputs = next;
  return true;
}

bool readTouchRegisters(uint16_t reg, uint8_t *data, uint8_t size) {
  Wire.beginTransmission(kTouchAddress);
  Wire.write(reg >> 8);
  Wire.write(reg & 0xFF);
  if (Wire.endTransmission(false) != 0 ||
      Wire.requestFrom(kTouchAddress, size) != size) return false;
  for (uint8_t i = 0; i < size; ++i) data[i] = Wire.read();
  return true;
}
bool initializeWaveshareRgbTouch() {
  // INT low while releasing reset selects GT911 address 0x5D.
  pinMode(kTouchInterrupt, OUTPUT);
  digitalWrite(kTouchInterrupt, LOW);
  delay(10);
  if (!setExpanderPin(1, false)) return false;
  delay(100);
  if (!setExpanderPin(1, true)) return false;
  delay(200);
  pinMode(kTouchInterrupt, INPUT);
  uint8_t productId[4];
  return readTouchRegisters(0x8140, productId, sizeof(productId));
}

TouchSample readWaveshareRgbTouch(uint16_t &x, uint16_t &y) {
  uint8_t status;
  if (!readTouchRegisters(0x814E, &status, 1) || !(status & 0x80)) {
    return TouchSample::kUnavailable;
  }
  const uint8_t count = status & 0x0F;
  uint8_t point[4] = {};
  const bool valid = count == 1 && readTouchRegisters(0x8150, point, 4);
  // Acknowledge every ready report, including finger-up and multi-touch.
  Wire.beginTransmission(kTouchAddress);
  Wire.write(0x81);
  Wire.write(0x4E);
  Wire.write(0);
  if (Wire.endTransmission() != 0) return TouchSample::kUnavailable;
  if (count == 0) return TouchSample::kReleased;
  if (!valid) return TouchSample::kCancelled;
  const uint16_t physicalX = point[0] | (point[1] << 8);
  const uint16_t physicalY = point[2] | (point[3] << 8);
  if (physicalX >= 800 || physicalY >= 480) return TouchSample::kCancelled;
  const auto logical = portrait.touch(physicalX, physicalY);
  x = logical.x;
  y = logical.y;
  return TouchSample::kPressed;
}

void readPointer(lv_indev_t *input, lv_indev_data_t *data) {
  static TouchTap finger;
  uint16_t x = 0, y = 0;
  bool wasDown = finger.active();
  auto sample = readWaveshareRgbTouch(x, y);
  bool released = finger.update(sample, x, y, millis());
  if (wasDown && !finger.active() && !released) lv_indev_reset(input, nullptr);
  data->state = finger.active() ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
  data->point = {finger.lastX, finger.lastY};
}

esp_lcd_panel_handle_t panel;
SemaphoreHandle_t frameDone;
std::atomic<uint32_t> frames{0};

bool IRAM_ATTR frameComplete(esp_lcd_panel_handle_t,
                             const esp_lcd_rgb_panel_event_data_t *, void *) {
  frames.fetch_add(1, std::memory_order_release);
  BaseType_t awake = pdFALSE;
  xSemaphoreGiveFromISR(frameDone, &awake);
  return awake == pdTRUE;
}

void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels) {
  portrait.draw(static_cast<uint16_t *>(back), *area, pixels);
  if (lv_display_flush_is_last(display)) {
    ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(panel, 0, 0, 800, 480, back));
    // Sample after queueing. Only reuse the old frame once DMA has released
    // it. Let the first frame settle on the glass before lighting the panel.
    const uint32_t start = frames.load(std::memory_order_acquire);
    while (frames.load(std::memory_order_acquire) - start < (frameReady ? 1U : 3U)) {
      if (!xSemaphoreTake(frameDone, pdMS_TO_TICKS(250))) ESP.restart();
    }
    std::swap(front, back);
    portrait.sync(static_cast<uint16_t *>(back), static_cast<uint16_t *>(front));
    frameReady = true;
    setPanelBacklight(backlightRequested);
  }
  lv_display_flush_ready(display);
}

bool initPanel() {
  if (settings.begin("buddy", false)) portrait.flipped = settings.getBool("flipped", false);
  if (!psramFound() || !Wire.begin(8, 9)) return false;
  Wire.setClock(400000);
  if (!writeExpander(kExpanderOutputAddress, expanderOutputs) ||
      !writeExpander(kExpanderModeAddress, 0x01) ||
      !setExpanderPin(3, false)) return false;
  delay(10);
  if (!setExpanderPin(3, true)) return false;
  delay(100);

  frameDone = xSemaphoreCreateBinary();
  if (!frameDone) return false;
  esp_lcd_rgb_panel_config_t config = {};
  config.clk_src = LCD_CLK_SRC_DEFAULT;
  config.timings.pclk_hz = kPixelClockHz;
  config.timings.h_res = 800;
  config.timings.v_res = 480;
  config.timings.hsync_pulse_width = config.timings.vsync_pulse_width = 4;
  config.timings.hsync_back_porch = config.timings.hsync_front_porch = 8;
  config.timings.vsync_back_porch = config.timings.vsync_front_porch = 8;
  config.timings.flags.hsync_idle_low = config.timings.flags.vsync_idle_low = true;
  config.timings.flags.pclk_active_neg = true;
  config.data_width = config.bits_per_pixel = 16;
  config.num_fbs = 2;
  config.bounce_buffer_size_px = 800 * kBounceBufferLines;
  config.dma_burst_size = 64;
  config.hsync_gpio_num = 46;
  config.vsync_gpio_num = 3;
  config.de_gpio_num = 5;
  config.pclk_gpio_num = 7;
  config.disp_gpio_num = -1;
  const int pins[] = {14, 38, 18, 17, 10, 39, 0, 45, 48, 47, 21, 1, 2, 42, 41, 40};
  memcpy(config.data_gpio_nums, pins, sizeof(pins));
  config.flags.fb_in_psram = true;
  ESP_ERROR_CHECK(esp_lcd_new_rgb_panel(&config, &panel));
  ESP_ERROR_CHECK(esp_lcd_rgb_panel_get_frame_buffer(panel, 2, &front, &back));
  esp_lcd_rgb_panel_event_callbacks_t callbacks = {};
  callbacks.on_frame_buf_complete = frameComplete;
  ESP_ERROR_CHECK(esp_lcd_rgb_panel_register_event_callbacks(panel, &callbacks, nullptr));
  ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
  ESP_ERROR_CHECK(esp_lcd_panel_init(panel));

  lv_init();
  lv_tick_set_cb([]() -> uint32_t { return millis(); });
  constexpr size_t bytes = Portrait::Width * Portrait::Rows * sizeof(uint16_t);
  void *strip = heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!strip) return false;
  auto *display = lv_display_create(Portrait::Width, Portrait::Height);
  lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
  lv_display_set_buffers(display, strip, nullptr, bytes, LV_DISPLAY_RENDER_MODE_PARTIAL);
  lv_display_set_flush_cb(display, flush);
  if (!initializeWaveshareRgbTouch()) return false;
  auto *input = lv_indev_create();
  lv_indev_set_type(input, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(input, readPointer);
  lv_timer_set_period(lv_indev_get_read_timer(input), 10);
  return true;
}
}  // namespace

void startPanel() {
  if (!initPanel()) {
    Serial.println("Panel or GT911 initialization failed");
    delay(3000);
    ESP.restart();
  }
}

void flipPanel() {
  portrait.flipped = !portrait.flipped;
  settings.putBool("flipped", portrait.flipped);
  lv_obj_invalidate(lv_screen_active());
}

void setPanelBacklight(bool on) {
  static bool retry = false;
  static uint32_t failedAt = 0;
  const bool changed = on != backlightRequested;
  backlightRequested = on;
  if (!frameReady) return;
  // A failed transmission may have reached the expander. Reassert the desired
  // state even if it matches our shadow register, without flooding the bus.
  if (retry) {
    if (!changed && millis() - failedAt < 100) return;
  } else if (bool(expanderOutputs & (1U << kBacklightPin)) == on) {
    return;
  }
  retry = !setExpanderPin(kBacklightPin, on);
  if (retry) failedAt = millis();
}
