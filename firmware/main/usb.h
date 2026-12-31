#pragma once
#include <stdbool.h>
// Lets flash.py set the board up over the USB cable. It sends lines and the board answers:
//   DASH ?            DASH state <what the board is doing>
//   DASH set <form>   DASH saved, or DASH error <why>. Only while the setup screen is showing.
//   DASH setup        restarts into the setup screen
void usb_start(bool in_setup);
void usb_state(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
