#pragma once

void startPanel();
void flipPanel();
// Call on the UI loop with the desired state. Failed I2C writes are retried.
void setPanelBacklight(bool on);
