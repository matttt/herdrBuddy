// Headless test using the actual firmware UI, LVGL pointer processing and RGB565.
#include <lvgl.h>
#include <png.h>
#include <ArduinoJson.h>
#include <cassert>
#include <iostream>
#include <string>
#include <vector>
#include "agents.h"
#include "attention.h"
#include "touch_input.h"
#include "portrait.h"

constexpr int Width = 480, Height = 800;
static Portrait portrait;
static uint16_t strip[Width * Portrait::Rows];
static uint16_t frame[Width * Height], lcd[2][Width * Height];
static uint16_t *front = lcd[0], *back = lcd[1];

static void flush(lv_display_t *d, const lv_area_t *area, uint8_t *pixels) {
  portrait.draw(back, *area, pixels);
  if (lv_display_flush_is_last(d)) {
    std::swap(front, back);
    portrait.sync(back, front);
    assert(!memcmp(front, back, sizeof frame));
  }
  lv_display_flush_ready(d);
}

static void readScreen() {
  for (int y = 0; y < Width; ++y) {
    for (int x = 0; x < Height; ++x) {
      const auto logical = portrait.touch(x, y);
      assert(logical.x >= 0 && logical.x < Width && logical.y >= 0 && logical.y < Height);
      frame[logical.y * Width + logical.x] = front[y * Height + x];
    }
  }
}
static lv_indev_data_t finger{};
static std::vector<uint32_t> opened;

static void tick(int ms = 60) {
  for (int i = 0; i < ms; i += 5) {
    lv_tick_inc(5);
    buddy::update();
    lv_timer_handler();
  }
}
static void point(int y, bool down) {
  finger.point = portrait.flipped ? portrait.touch(Height - 1 - y, 255)
                                  : portrait.touch(y, Width - 1 - 255);
  finger.state = down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
  tick();
}
static void tap(int y) {
  point(y, true);
  point(y, false);
}
static void packet(const std::string &s) {
  for (auto c : s) buddy::receive(c);
  buddy::receive('\n');
  tick();
}
static void assertFits() {
  auto *list = lv_obj_get_child(lv_screen_active(), -1);
  assert(lv_obj_get_scroll_right(list) <= 0 && lv_obj_get_scroll_bottom(list) <= 0);
  for (uint32_t i = 0; i < lv_obj_get_child_count(list); ++i) {
    lv_area_t area;
    lv_obj_get_coords(lv_obj_get_child(list, i), &area);
    assert(area.x1 >= 0 && area.x2 < Width && area.y1 >= 0 && area.y2 < Height);
  }
}
static void capture(const char *file) {
  readScreen();
  png_image image{};
  image.version = PNG_IMAGE_VERSION;
  image.width = Width;
  image.height = Height;
  image.format = PNG_FORMAT_RGB;
  std::vector<unsigned char> rgb;
  for (uint16_t p : frame) {
    rgb.push_back((p >> 11) * 255 / 31);
    rgb.push_back(((p >> 5) & 63) * 255 / 63);
    rgb.push_back((p & 31) * 255 / 31);
  }
  if (!png_image_write_to_file(&image, file, 0, rgb.data(), 0, nullptr)) std::abort();
}

int main(int argc, char **argv) {
  lv_init();
  auto *display = lv_display_create(Width, Height);
  lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
  lv_display_set_buffers(display, strip, nullptr, sizeof strip, LV_DISPLAY_RENDER_MODE_PARTIAL);
  lv_display_set_flush_cb(display, flush);
  auto *input = lv_indev_create();
  lv_indev_set_type(input, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(input, [](lv_indev_t *, lv_indev_data_t *data) { *data = finger; });
  buddy::begin([](uint32_t id) { opened.push_back(id); }, [] {
    portrait.flipped = !portrait.flipped;
    lv_obj_invalidate(lv_screen_active());
  });
  tick();
  assert(!buddy::connected() && !buddy::backlightOn());
  assertFits();
  std::string demo;
  std::getline(std::cin, demo);
  packet(demo);
  assert(buddy::connected());
  tick(150);
  if (argc <= 2) {
    // A white part of the illustration should be between black and white.
    assert(front[60 * 800 + 70] > 0 && front[60 * 800 + 70] < 0xffff);
  }
  tick(330);
  if (argc > 2) {
    if (!buddy::backlightOn()) tap(140);
    capture(argv[1]);
    return 0;
  }
  assertFits();
  assert(buddy::backlightOn() && buddy::attention::activeId());
  capture("attention.png");
  // Repeated packets do not reset the deadline. Inspect both sides of 15s.
  for (int i = 0; i < 14; ++i) {
    tick(940);
    packet(demo);
  }
  assert(buddy::attention::activeId());
  assert(front[60 * 800 + 70] == 0xffff);
  tick(630);
  assert(buddy::attention::activeId());
  assert(front[60 * 800 + 70] < 0xffff);
  tick(500);
  assert(!buddy::attention::activeId() && buddy::backlightOn());
  capture(argc > 1 ? argv[1] : "preview.png");
  // Holding the header flips the whole panel and the inverse touch map.
  std::vector<uint16_t> original(front, front + Width * Height);
  point(25, true);
  tick(650);
  point(25, false);
  assert(portrait.flipped && opened.empty());
  for (int i = 0; i < Width * Height; ++i) assert(original[i] == front[Width * Height - 1 - i]);
  JsonDocument source;
  auto error = deserializeJson(source, demo);
  assert(!error && source["agents"].size() == 8);
  tap(144);
  tap(752);
  assert(opened.size() == 2 && opened[0] == source["agents"][0]["id"].as<uint32_t>());
  assert(opened[1] == source["agents"][7]["id"].as<uint32_t>());
  point(144, true);
  point(236, true);
  point(236, false);
  assert(opened.size() == 2);
  tap(80); // Collapse Needs you
  tap(192);
  assert(opened.size() == 3 && opened.back() == source["agents"][1]["id"].as<uint32_t>());
  tap(80);
  point(144, true);
  packet(R"({"agents":[{"id":900,"space":"new","state":"working"}]})");
  point(144, false);
  assert(opened.back() == opened.front()); // row under the finger was pinned
  packet(std::string(buddy::MaxLine + 2, 'a'));
  packet(R"({"agents":[{"state":"working"}]})");
  packet("garbage");
  assert(!buddy::backlightOn());
  tap(144); // A wake cannot activate the underlying agent.
  assert(buddy::backlightOn() && opened.size() == 4);
  tap(144);
  assert(opened.back() == 900);
  packet(R"({"agents":[]})");
  assertFits();
  packet(R"({"error":"Herdr unavailable"})");
  assertFits();
  tap(144);
  assert(opened.size() == 5);
  std::string many = "{\"agents\":[";
  for(int i = 1; i <= 32; ++i) {
    if (i > 1) many += ",";
    many += "{\"state\":\"working\",\"space\":\"Row\",\"id\":" + std::to_string(i) + "}";
  }
  packet(many + "]}");
  for (int y = 740; y > 100; y -= 35) point(y, true);
  point(110, false);
  tick(1000);
  assert(opened.size() == 5);
  tap(300);
  assert(opened.size() == 6 && opened.back() > 5);
  tick(5100);
  assert(!buddy::connected());
  tap(144);
  assert(opened.size() == 6);
  packet(demo);
  tick(500);
  tap(638); // Open in the notification
  assert(opened.size() == 7 && opened.back() == opened.front());
  assert(!buddy::attention::activeId() && buddy::backlightOn());
  packet(demo);
  assert(!buddy::attention::activeId());
  const std::string idle = R"({"agents":[{"id":51,"space":"Chat","state":"idle"}]})";
  packet(idle);
  assert(!buddy::backlightOn());
  tap(140);
  for (int i = 0; i < 14; ++i) {
    tick(940);
    packet(idle);
  }
  assert(buddy::backlightOn() && opened.size() == 7);
  tick(1050);
  assert(!buddy::backlightOn());
  const std::string blocked = R"({"agents":[{"id":51,"space":"Chat","state":"blocked"}]})";
  packet(blocked);
  assert(buddy::backlightOn() && buddy::attention::activeId() == 51);
  packet(R"({"agents":[{"id":52,"space":"Tools","state":"blocked"},{"id":51,"state":"blocked"}]})");
  assert(buddy::attention::activeId() == 52);
  packet(R"({"agents":[{"id":51,"state":"blocked"},{"id":52,"state":"blocked","age":"2m"}]})");
  assert(buddy::attention::activeId() == 52);
  tick(500);
  tap(638);
  assert(opened.size() == 8 && opened.back() == 52);
  packet(idle);
  assert(!buddy::backlightOn());
  packet(blocked);
  assert(buddy::attention::activeId() == 51);
  packet(idle);
  assert(!buddy::backlightOn() && !buddy::attention::activeId());
  packet(R"({"agents":[{"id":1,"state":"blocked"},{"id":2,"state":"blocked"}]})");
  tick(500);
  assert(buddy::attention::activeId() == 1);
  tap(200); // Dismiss, then display the next arrival from the same packet.
  assert(opened.size() == 8 && buddy::attention::activeId() == 2);
  tick(500);
  point(638, true);
  packet(idle); // The request was resolved before Open was released.
  point(638, false);
  assert(opened.size() == 8 && !buddy::backlightOn());
  packet(blocked);
  tick(5200);
  assert(!buddy::connected() && !buddy::backlightOn() && !buddy::attention::activeId());
  TouchTap touch;
  touch.update(TouchSample::kPressed, 1, 2, 1);
  touch.update(TouchSample::kCancelled, 0, 0, 3);
  assert(!touch.update(TouchSample::kReleased, 0, 0, 4));
  touch.update(TouchSample::kPressed, 1, 2, 10);
  assert(!touch.update(TouchSample::kReleased, 0, 0, 520));
  std::cout << "LVGL display and touch tests passed\n";
}
