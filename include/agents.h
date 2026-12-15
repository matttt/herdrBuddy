#pragma once
#include <stdint.h>
#include <stddef.h>

namespace buddy {
constexpr size_t MaxLine = 12288;
void begin(void (*focus)(uint32_t), void (*flip)());
void receive(char byte);
void update();
bool connected();
bool backlightOn();
}
