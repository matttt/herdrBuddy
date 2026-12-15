#include "attention.h"
#include "agents.h"
#include <lvgl.h>
#include <src/libs/rle/lv_rle.h>
#include <cstdlib>
#ifdef ARDUINO
#include <esp_heap_caps.h>
#endif

namespace buddy {
namespace {
constexpr int Width = 480, Height = 800, NameWidth = Width - 68;
constexpr uint32_t AlertMs = 15000, WakeMs = 15000, FadeMs = 450;
lv_obj_t *shield, *alert, *spaceName;
bool lit = false, manualWake = false, fadingOut = false;
uint32_t target = 0, started = 0;
void (*openAgent)(uint32_t);

// The supplied sketch in LVGL RGB565 RLE, with room for the live space
// label. Decode once, rather than once per strip of every animation frame.
const lv_image_dsc_t *artwork() {
  static lv_image_dsc_t image{};
  constexpr size_t bytes = Width * Height * sizeof(uint16_t);
#ifdef ARDUINO
  extern const uint8_t data[] asm("_binary_assets_attention_rle_start");
  extern const uint8_t end[] asm("_binary_assets_attention_rle_end");
  const size_t length = end - data;
  auto *pixels = static_cast<uint8_t *>(heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
#else
  #include "attention_data.h"
  const size_t length = sizeof data;
  auto *pixels = static_cast<uint8_t *>(malloc(bytes));
#endif
  if (!pixels || lv_rle_decompress(data, length, pixels, bytes, 2) != bytes) abort();
  image.header.magic = LV_IMAGE_HEADER_MAGIC;
  image.header.cf = LV_COLOR_FORMAT_RGB565;
  image.header.w = Width;
  image.header.h = Height;
  image.header.stride = Width * 2;
  image.data_size = bytes;
  image.data = pixels;
  return &image;
}

lv_obj_t *surface(lv_obj_t *parent, int x, int y, int w, int h) {
  auto *o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_size(o, w, h);
  return o;
}
}  // namespace

bool backlightOn() { return lit; }

namespace attention {
void begin(void (*open)(uint32_t)) {
  openAgent = open;
  // The opaque shield also provides a black starting frame when an alert
  // wakes the LCD. It consumes the entire wake contact, including its release.
  shield = surface(lv_layer_top(), 0, 0, Width, Height);
  lv_obj_set_style_bg_color(shield, lv_color_black(), 0);
  lv_obj_set_style_bg_opa(shield, LV_OPA_COVER, 0);
  lv_obj_add_event_cb(shield, [](lv_event_t *) {
    lv_indev_wait_release(lv_indev_active());
    manualWake = lit = true;
    lv_obj_add_flag(shield, LV_OBJ_FLAG_HIDDEN);
  }, LV_EVENT_PRESSED, nullptr);

  alert = surface(lv_layer_top(), 0, 0, Width, Height);
  lv_obj_add_flag(alert, LV_OBJ_FLAG_HIDDEN);
  auto *art = lv_image_create(alert);
  lv_image_set_src(art, artwork());
  lv_obj_remove_flag(art, LV_OBJ_FLAG_CLICKABLE);

  spaceName = lv_label_create(alert);
  lv_obj_set_width(spaceName, NameWidth);
  lv_obj_set_style_text_align(spaceName, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_color(spaceName, lv_color_hex(0x201f20), 0);
  lv_obj_align(spaceName, LV_ALIGN_CENTER, 0, 100);

  // Slightly enlarge the hand-drawn Open outline's touch target.
  auto *button = surface(alert, 159, 598, 145, 79);
  lv_obj_set_style_bg_color(button, lv_color_hex(0xf38d45), LV_STATE_PRESSED);
  lv_obj_set_style_bg_opa(button, LV_OPA_20, LV_STATE_PRESSED);
  lv_obj_set_style_radius(button, 15, 0);
  lv_obj_add_event_cb(button, [](lv_event_t *) {
    if (target) openAgent(target);
    hide();
  }, LV_EVENT_SHORT_CLICKED, nullptr);
  lv_obj_add_event_cb(alert, [](lv_event_t *) { hide(); }, LV_EVENT_SHORT_CLICKED, nullptr);
}

uint32_t activeId() { return target; }

void show(uint32_t id, const char *name) {
  target = id;
  started = lv_tick_get();
  lit = true;
  manualWake = fadingOut = false;
  // Keep the live label inside the gap between the hand and the Open
  // button, even when the bridge supplies a long unbroken space name.
  lv_point_t size;
  const lv_font_t *font = &lv_font_montserrat_24;
  lv_text_get_size(&size, name, font, 0, 0, NameWidth, LV_TEXT_FLAG_NONE);
  if (size.y > 60) font = &lv_font_montserrat_18;
  lv_obj_set_style_text_font(spaceName, font, 0);
  lv_label_set_text(spaceName, name);
  lv_obj_remove_flag(alert, LV_OBJ_FLAG_HIDDEN);
  lv_obj_fade_in(alert, FadeMs, 0);
}

void hide() {
  lv_anim_delete(alert, nullptr);
  lv_obj_add_flag(alert, LV_OBJ_FLAG_HIDDEN);
  target = 0;
}

void update(bool needsInput) {
  if (target) {
    const uint32_t elapsed = lv_tick_elaps(started);
    if (elapsed >= FadeMs) lv_obj_add_flag(shield, LV_OBJ_FLAG_HIDDEN);
    if (elapsed >= AlertMs + FadeMs) hide();
    else if (!fadingOut && elapsed >= AlertMs) {
      lv_obj_fade_out(alert, FadeMs, 0);
      fadingOut = true;
    }
  }
  if (manualWake && lv_display_get_inactive_time(nullptr) >= WakeMs) manualWake = false;
  lit = needsInput || manualWake;
  if (!lit) lv_obj_remove_flag(shield, LV_OBJ_FLAG_HIDDEN);
  else if (!target) lv_obj_add_flag(shield, LV_OBJ_FLAG_HIDDEN);
}
}  // namespace attention
}  // namespace buddy
