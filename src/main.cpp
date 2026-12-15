#include <Arduino.h>
#include <lvgl.h>
#include "agents.h"
#include "panel.h"

namespace {
Stream *linkPort = nullptr;
uint32_t lastByte = 0;

void sendFocus(uint32_t id) {
  if (linkPort) linkPort->printf("{\"focus\":%lu}\n", static_cast<unsigned long>(id));
}

void readLink() {
  // Keep an incoming line and all tap replies on the same connector.
  if (linkPort && !buddy::connected() && millis() - lastByte > 1500) {
    linkPort = nullptr;
    buddy::receive('\n');
  }
  if (!linkPort) {
    if (Serial0.available() > 0) linkPort = &Serial0;
    else if (Serial.available() > 0) linkPort = &Serial;
  }
  if (!linkPort || linkPort->available() <= 0) return;
  lastByte = millis();
  for (int i = 0; i < 1024 && linkPort->available() > 0; ++i) {
    buddy::receive(linkPort->read());
  }
}
}  // namespace

void setup() {
  // Native USB CDC can deliver a full snapshot in one burst. USB TO UART
  // runs at 115200 baud and needs room while the display swaps frames.
  Serial.setRxBufferSize(16384);
  Serial.begin(115200);
  Serial0.setRxBufferSize(4096);
  Serial0.begin(115200);
  startPanel();
  buddy::begin(sendFocus, flipPanel);
}

void loop() {
  static uint32_t lastHello = 0;
  readLink();
  buddy::update();
  setPanelBacklight(buddy::backlightOn());
  if (!buddy::connected() && millis() - lastHello >= 1000) {
    Serial0.println("{\"buddy\":1}");
    Serial.println("{\"buddy\":1}");
    lastHello = millis();
  }
  lv_timer_handler();
  delay(2);
}
