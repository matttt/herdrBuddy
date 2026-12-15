#pragma once
#include <lvgl.h>
#include <src/draw/sw/lv_draw_sw_utils.h>
#include <algorithm>
#include <cstring>

// The panel scans 800 x 480. LVGL draws 480 x 800 in small internal RAM
// strips, so the transpose reads SRAM and writes contiguous rows to PSRAM.
class Portrait {
 public:
  static constexpr int Width = 480, Height = 800, Rows = 32;
  bool flipped = false;

  lv_point_t touch(int x, int y) const {
    if (flipped) return {y, Height - 1 - x};
    return {Width - 1 - y, x};
  }

  void draw(uint16_t *back, const lv_area_t &a, const uint8_t *pixels) {
    const int x = flipped ? Height - 1 - a.y2 : a.y1;
    const int y = flipped ? a.x1 : Width - 1 - a.x2;
    const int w = lv_area_get_width(&a), h = lv_area_get_height(&a);
    lv_draw_sw_rotate(pixels, back + y * Height + x, w, h,
                      lv_draw_buf_width_to_stride(w, LV_COLOR_FORMAT_RGB565),
                      Height * sizeof(uint16_t),
                      flipped ? LV_DISPLAY_ROTATION_270 : LV_DISPLAY_ROTATION_90,
                      LV_COLOR_FORMAT_RGB565);
    left = std::min(left, x);
    right = std::max(right, x + h);
    top = std::min(top, y);
    bottom = std::max(bottom, y + w);
  }

  // Once DMA releases the old frame, bring it up to date for the next patch.
  void sync(uint16_t *back, const uint16_t *front) {
    for (int y = top; y < bottom; ++y) {
      const int offset = y * Height + left;
      memcpy(back + offset, front + offset, (right - left) * sizeof(uint16_t));
    }
    left = Height;
    top = Width;
    right = bottom = 0;
  }

 private:
  int left = Height, right = 0, top = Width, bottom = 0;
};
