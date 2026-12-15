#pragma once
#include <stdint.h>

namespace buddy::attention {
void begin(void (*open)(uint32_t));
void show(uint32_t id, const char *name);
void hide();
void update(bool needsInput);
uint32_t activeId();
}
