#pragma once

#include <stdint.h>

enum class TouchSample { kUnavailable, kReleased, kPressed, kCancelled };

// A contact produces at most one tap, on release. Invalid multi-touch or a
// stalled controller cancels the contact until all fingers have lifted.
class TouchTap {
 public:
  bool update(TouchSample sample, uint16_t x, uint16_t y, uint32_t now) {
    if (pressed_ && now - lastReportMs_ > 500) cancelled_ = true;
    if (sample == TouchSample::kUnavailable) return false;
    lastReportMs_ = now;
    if (sample == TouchSample::kCancelled) {
      cancelled_ = true;
      return false;
    }
    if (sample == TouchSample::kPressed) {
      if (!pressed_) {
        startX = x;
        startY = y;
        ++contact;
      }
      lastX = x;
      lastY = y;
      pressed_ = true;
      return false;
    }
    const bool tapped = pressed_ && !cancelled_;
    pressed_ = false;
    cancelled_ = false;
    return tapped;
  }

  // A finger is down and has not been cancelled; drags can follow it.
  bool active() const { return pressed_ && !cancelled_; }

  uint16_t startX = 0, startY = 0, lastX = 0, lastY = 0;
  uint32_t contact = 0;  // Increments for each new contact.

 private:
  bool pressed_ = false;
  bool cancelled_ = false;
  uint32_t lastReportMs_ = 0;
};
