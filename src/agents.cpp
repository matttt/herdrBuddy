#include "agents.h"
#include "attention.h"
#include <lvgl.h>
#include <ArduinoJson.h>
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace buddy {
namespace {
constexpr int Width = 480, Height = 800, Margin = 12;
constexpr int ButtonWidth = Width - 2 * Margin, StatusX = ButtonWidth - 30;
constexpr int MaxRows = 32, RowHeight = 80, HeadingHeight = 48, Top = 56;
static_assert(Top + 2 * HeadingHeight + 8 * RowHeight <= Height);
constexpr uint32_t Paper = 0xf6f5f2, Ink = 0x262629, Muted = 0x696970;
constexpr uint32_t Selected = 0xe3e2df, Orange = 0xd97755;
constexpr uint32_t Colors[] = {0xc23f29, 0x177954, 0x3468bf, 0x64646b};
constexpr const char *Headings[] = {"Needs you", "Done", "Working", "Idle"};
constexpr const char *States[] = {"blocked", "done", "working", "idle"};

struct Agent {
  uint32_t id;
  int state, depth;
  bool focused;
  char space[37], title[65], app[13], age[7];
};
struct Snapshot {
  int count, total;
  Agent rows[MaxRows];
  char error[64];
};

Snapshot current{}, incoming{};
bool online = false, pending = false, redraw = false, folded[4]{};
uint32_t lastPacket;
void (*requestFocus)(uint32_t);
lv_obj_t *list, *countLabel, *connection;
char line[MaxLine + 1];
size_t used = 0;

const Agent *blocked(const Snapshot &snapshot, uint32_t id) {
  for (int i = 0; i < snapshot.count; ++i) {
    const Agent &a = snapshot.rows[i];
    if (a.id == id && a.state == 0) return &a;
  }
  return nullptr;
}

// Keep IDs only for this uninterrupted "Needs you" interval. A new one
// takes priority. Simultaneous arrivals get a turn in list order.
uint32_t announced[MaxRows];
int announcedCount = 0;
bool needsInput = false;

void reconcileAlerts(const Snapshot &next) {
  announcedCount = std::remove_if(announced, announced + announcedCount,
      [&](uint32_t id) { return !blocked(next, id); }) - announced;
  needsInput = false;
  if (attention::activeId() && !blocked(next, attention::activeId())) attention::hide();
  for (int i = 0; i < next.count; ++i) {
    const Agent &a = next.rows[i];
    if (a.state != 0) continue;
    needsInput = true;
    if (!blocked(current, a.id)) {
      // A newly blocked agent should be visible immediately, even if the
      // previous alert's fifteen seconds have not elapsed yet.
      attention::show(a.id, *a.space ? a.space : a.title);
      announced[announcedCount++] = a.id;
      break;
    }
  }
}

void nextAlert() {
  if (!needsInput || attention::activeId()) return;
  for (int i = 0; i < current.count; ++i) {
    const Agent &a = current.rows[i];
    const auto end = announced + announcedCount;
    if (a.state != 0 || std::find(announced, end, a.id) != end) continue;
    attention::show(a.id, *a.space ? a.space : a.title);
    announced[announcedCount++] = a.id;
    return;
  }
}

bool parse() {
  JsonDocument doc;
  if (deserializeJson(doc, line, used, DeserializationOption::NestingLimit(4))) return false;
  memset(&incoming, 0, sizeof incoming);
  if (const char *error = doc["error"].as<const char *>()) {
    snprintf(incoming.error, sizeof incoming.error, "%s", error);
    return true;
  }
  JsonArrayConst rows = doc["agents"].as<JsonArrayConst>();
  if (rows.isNull() || rows.size() > MaxRows) return false;
  incoming.total = std::max(int(rows.size()), doc["total"] | 0);
  for (JsonObjectConst row : rows) {
    auto &a = incoming.rows[incoming.count];
    a.id = row["id"].as<uint32_t>();
    a.depth = row["depth"] | 0;
    if (!a.id || a.depth < 0 || a.depth > 3 || (incoming.count == 0 && a.depth)) return false;
    for (int i = 0; i < incoming.count; ++i)
      if (incoming.rows[i].id == a.id) return false;
    while (a.state < 4 && strcmp(row["state"] | "", States[a.state])) ++a.state;
    if (a.state == 4) return false;
    a.focused = row["focused"] | false;
    snprintf(a.space, sizeof a.space, "%s", row["space"] | "");
    snprintf(a.title, sizeof a.title, "%s", row["title"] | "");
    snprintf(a.age, sizeof a.age, "%s", row["age"] | "");
    snprintf(a.app, sizeof a.app, "%s", row["app"] | "");
    ++incoming.count;
  }
  return true;
}

lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h, uint32_t color, int radius = 0) {
  auto *o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_size(o, w, h);
  lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  if (radius) lv_obj_set_style_radius(o, radius, 0);
  return o;
}

lv_obj_t *label(lv_obj_t *parent, int x, const char *text, uint32_t color,
                const lv_font_t *font = &lv_font_montserrat_18, int width = 0) {
  auto *o = lv_label_create(parent);
  lv_obj_set_style_text_font(o, font, 0);
  lv_obj_set_style_text_color(o, lv_color_hex(color), 0);
  if (width) {
    lv_obj_set_size(o, width, lv_font_get_line_height(font));
    lv_label_set_long_mode(o, LV_LABEL_LONG_MODE_DOTS);
  }
  lv_label_set_text(o, text);
  lv_obj_align(o, LV_ALIGN_LEFT_MID, x, 0);
  return o;
}

// Keep a swipe from firing a row even when the whole list fits on screen.
void touch(lv_event_t *event) {
  static lv_point_t down;
  static bool moved;
  auto *input = lv_indev_active();
  if (!input) return;
  lv_point_t p;
  lv_indev_get_point(input, &p);
  if (lv_event_get_code(event) == LV_EVENT_PRESSED) {
    down = p;
    moved = false;
  }
  if (abs(p.x - down.x) > 14 || abs(p.y - down.y) > 14) moved = true;
  if (moved || lv_event_get_code(event) != LV_EVENT_SHORT_CLICKED || !online ||
      !lv_obj_hit_test(lv_event_get_target_obj(event), &p)) return;
  auto *a = static_cast<Agent *>(lv_event_get_user_data(event));
  requestFocus(a->id);
}

lv_obj_t *button(int y, int height, bool selected) {
  auto *o = box(list, Margin, y, ButtonWidth, height, selected ? Selected : Paper, 10);
  lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_color(o, lv_color_hex(0xd6d5d1), LV_STATE_PRESSED);
  return o;
}

void heading(int group, int count, int y) {
  auto *o = button(y, HeadingHeight, false);
  char text[40];
  snprintf(text, sizeof text, "%s   %d", Headings[group], count);
  label(o, 12, text, Colors[group], &lv_font_montserrat_16);
  label(o, StatusX - 6, folded[group] ? LV_SYMBOL_RIGHT : LV_SYMBOL_DOWN, Muted, &lv_font_montserrat_14);
  lv_obj_add_event_cb(o, [](lv_event_t *event) {
    auto &hide = *static_cast<bool *>(lv_event_get_user_data(event));
    hide = !hide;
    redraw = true;
  }, LV_EVENT_SHORT_CLICKED, &folded[group]);
}

// Tiny pixel glyph at the same scale as the row text.
void claudeIcon(lv_event_t *event) {
  lv_area_t area;
  lv_obj_get_coords(lv_event_get_target_obj(event), &area);
  auto *layer = lv_event_get_layer(event);
  lv_draw_rect_dsc_t rect;
  lv_draw_rect_dsc_init(&rect);
  auto fill = [&](int x, int y, int w, int h, uint32_t color) {
    rect.bg_color = lv_color_hex(color);
    lv_area_t r = {area.x1 + x, area.y1 + y, area.x1 + x + w - 1, area.y1 + y + h - 1};
    lv_draw_rect(layer, &rect, &r);
  };
  fill(3, 1, 20, 13, Orange);
  fill(0, 7, 26, 4, Orange);
  for (int x : {5, 9, 15, 19}) fill(x, 14, 2, 4, Orange);
  for (int x : {7, 17}) fill(x, 5, 2, 4, 0x5c382f);
}

void row(Agent &a, int y) {
  auto *o = button(y, RowHeight, a.focused);
  for (auto code : {LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_SHORT_CLICKED})
    lv_obj_add_event_cb(o, touch, code, &a);
  const int inset = a.depth * 20;
  const bool detail = *a.space && *a.title && strcmp(a.title, a.space);
  const int firstLine = detail ? -13 : 0;
  const int iconY = RowHeight / 2 + firstLine;
  if (a.depth) {
    auto *arrow = label(o, inset - 8, LV_SYMBOL_RIGHT, Muted, &lv_font_montserrat_14);
    lv_obj_set_y(arrow, firstLine);
  }
  if (strstr(a.app, "claude")) {
    auto *icon = box(o, inset + 11, iconY - 10, 26, 20, Paper);
    lv_obj_set_style_bg_opa(icon, LV_OPA_TRANSP, 0);
    lv_obj_add_event_cb(icon, claudeIcon, LV_EVENT_DRAW_MAIN, nullptr);
  } else {
    const bool codex = strstr(a.app, "codex");
    auto *icon = box(o, inset + 12, iconY - 12, 24, 24, codex ? 0x3468bf : Muted, 6);
    auto *mark = label(icon, 0, codex ? ">_" : "*", 0xffffff, &lv_font_montserrat_14);
    lv_obj_center(mark);
  }
  const int x = 50 + inset;
  const uint32_t ink = a.state == 3 && !a.focused ? 0x535359 : Ink;
  const char *name = *a.space ? a.space : a.title;
  const int ageWidth = lv_text_get_width(a.age, strlen(a.age), &lv_font_montserrat_16, 0);
  const int textEnd = std::min(StatusX - 26, ButtonWidth - Margin - ageWidth - 12);
  auto *primary = label(o, x, name, ink, &lv_font_montserrat_20, textEnd - x);
  lv_obj_set_y(primary, firstLine);
  if (detail) {
    auto *secondary = label(o, x, a.title, Muted, &lv_font_montserrat_18, textEnd - x);
    lv_obj_set_y(secondary, 14);
  }
  auto *age = label(o, 0, a.age, Muted, &lv_font_montserrat_16);
  lv_obj_align(age, LV_ALIGN_RIGHT_MID, -Margin, 14);
  if (a.state == 0) {
    auto *flag = box(o, StatusX - 13, 13, 26, 26, 0xf7d5cb, 8);
    lv_obj_center(label(flag, 0, "!", Colors[0], &lv_font_montserrat_20));
  } else if (a.state == 2) {
    auto *working = label(o, StatusX - 8, LV_SYMBOL_REFRESH, Colors[2], &lv_font_montserrat_16);
    lv_obj_set_y(working, -14);
  } else {
    auto *dot = box(o, StatusX - 6, 20, 12, 12, Colors[1], 6);
    if (a.state == 3) {
      lv_obj_set_style_bg_opa(dot, LV_OPA_TRANSP, 0);
      lv_obj_set_style_border_width(dot, 2, 0);
      lv_obj_set_style_border_color(dot, lv_color_hex(0xa3a3aa), 0);
    }
  }
}

void render() {
  const int scroll = lv_obj_get_scroll_y(list);
  lv_obj_clean(list);
  lv_label_set_text(connection, online ? LV_SYMBOL_USB "  USB connected" : LV_SYMBOL_USB "  USB offline");
  lv_obj_set_style_text_color(connection, lv_color_hex(online ? 0x227357 : Muted), 0);
  if (!current.count) {
    lv_label_set_text(countLabel, online && !*current.error ? "0" : "");
    const char *message = !online ? "Waiting for the Mac bridge" :
                          *current.error ? current.error : "No active agents";
    auto *title = label(list, 0, message, Ink, &lv_font_montserrat_24, Width - 48);
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(title, LV_ALIGN_CENTER, 0, -20);
    const char *hint = !online ? "Connect Buddy over USB and start\nHerdr Buddy.command on your Mac." :
                       *current.error ? "Check Herdr on your Mac." : "Start an agent in Herdr to see it here.";
    auto *subtitle = label(list, 0, hint, Muted);
    lv_obj_set_style_text_align(subtitle, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(subtitle, LV_ALIGN_CENTER, 0, 28);
    return;
  }
  if (current.total == current.count) lv_label_set_text_fmt(countLabel, "%d", current.count);
  else lv_label_set_text_fmt(countLabel, "%d of %d", current.count, current.total);

  // Each helper stays with its parent, even when it needs attention first.
  int groups[MaxRows], counts[4]{};
  for (int i = 0; i < current.count;) {
    int end = i + 1, group = current.rows[i].state;
    while (end < current.count && current.rows[end].depth)
      group = std::min(group, current.rows[end++].state);
    counts[group] += end - i;
    while (i < end) groups[i++] = group;
  }
  int y = 0;
  for (int group = 0; group < 4; ++group) {
    if (!counts[group]) continue;
    heading(group, counts[group], y);
    y += HeadingHeight;
    if (folded[group]) continue;
    for (int i = 0; i < current.count; ++i) {
      if (groups[i] != group) continue;
      row(current.rows[i], y);
      y += RowHeight;
    }
  }
  lv_obj_update_layout(list);
  lv_obj_scroll_to_y(list, std::clamp(scroll, 0, std::max(0, y - (Height - Top))), LV_ANIM_OFF);
}
}  // namespace

void begin(void (*focus)(uint32_t), void (*flip)()) {
  requestFocus = focus;
  auto *screen = lv_screen_active();
  lv_obj_remove_style_all(screen);
  lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_color(screen, lv_color_hex(Paper), 0);
  lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
  auto *top = box(screen, 0, 0, Width, Top, Paper);
  static auto flipDisplay = flip;
  lv_obj_add_flag(top, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(top, [](lv_event_t *) {
    lv_indev_wait_release(lv_indev_active());
    flipDisplay();
  }, LV_EVENT_LONG_PRESSED, nullptr);
  label(top, 23, "Agents", Ink, &lv_font_montserrat_24);
  countLabel = label(top, 126, "", Muted, &lv_font_montserrat_20);
  connection = label(top, 0, "", Muted, &lv_font_montserrat_16);
  lv_obj_align(connection, LV_ALIGN_RIGHT_MID, -24, 0);
  box(top, 0, Top - 1, Width, 1, 0xdad9d5);
  list = box(screen, 0, Top, Width, Height - Top, Paper);
  lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(list, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_AUTO);
  lv_obj_set_style_width(list, 4, LV_PART_SCROLLBAR);
  lv_obj_set_style_bg_color(list, lv_color_hex(0xbdbcb9), LV_PART_SCROLLBAR);
  lv_obj_set_style_bg_opa(list, LV_OPA_COVER, LV_PART_SCROLLBAR);
  attention::begin([](uint32_t id) {
    if (online && blocked(pending ? incoming : current, id)) requestFocus(id);
  });
  render();
}

void receive(char c) {
  if (c != '\n') {
    if (used < MaxLine) line[used++] = c;
    else used = MaxLine + 1;  // Discard through the next newline.
    return;
  }
  if (used && used <= MaxLine) {
    // Never let a partial, invalid update replace the displayed list.
    pending = parse();
    if (pending) lastPacket = lv_tick_get();
  }
  used = 0;
}

void update() {
  if ((online || pending) && lv_tick_elaps(lastPacket) > 5000) {
    online = pending = false;
    memset(&current, 0, sizeof current);
    reconcileAlerts(current);
    attention::update(false);
    redraw = true;
  }
  // Don't move a different agent under a finger or interrupt a swipe.
  for (auto *p = lv_indev_get_next(nullptr); p; p = lv_indev_get_next(p))
    if (lv_indev_get_state(p) == LV_INDEV_STATE_PRESSED) return;
  if (lv_obj_is_scrolling(list)) return;
  if (pending) {
    const bool changed = !online || memcmp(&current, &incoming, sizeof current) != 0;
    if (changed) reconcileAlerts(incoming);
    redraw |= changed;
    online = true;
    current = incoming;
    pending = false;
  }
  if (redraw) {
    render();
    redraw = false;
  }
  nextAlert();
  attention::update(needsInput);
}

bool connected() { return online; }
}  // namespace buddy
