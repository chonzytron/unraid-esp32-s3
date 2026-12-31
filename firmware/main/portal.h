#pragma once
#include "settings.h"
// Starts the board's own Wi-Fi and setup page. Fills in what the screen should show.
void portal_start(const settings_t *current, char ssid[32], char password[12]);
// Reads settings in the form's own encoding, saves them, and restarts the board soon after. Anything left
// empty keeps its current value. Returns NULL, or what is wrong.
const char *portal_apply(const char *form);
bool portal_in_use(void);  // a phone has joined
