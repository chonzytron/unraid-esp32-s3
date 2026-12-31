// Turns any PNG into one 96 x 96 icon the screen can draw, using little memory whatever its size.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ICON_PX 96
#define ICON_BYTES (ICON_PX * ICON_PX * 3)  // RGB565 plane, then an alpha plane

// *dark is set when the picture would vanish on a dark background.
bool icon_from_png(const uint8_t *png, size_t len, uint8_t *out, bool *dark);
