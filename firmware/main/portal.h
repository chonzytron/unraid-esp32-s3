#pragma once
#include "settings.h"
// Starts the board's own Wi-Fi and setup page. Fills in what the screen should show.
void portal_start(const settings_t *current, char ssid[32], char password[12]);
bool portal_in_use(void);  // a phone has joined
