// Turns a JPEG of any size into one 800 x 480 picture while it is still arriving, so the file itself is never
// held in memory. Plain C with no board code, so it is tested on a PC.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PHOTO_W 800
#define PHOTO_H 480
#define PHOTO_BYTES (PHOTO_W * PHOTO_H * 2)

// Reads up to n bytes of the file into buf and returns how many. 0 at the end.
typedef int (*photo_read_t)(void *ctx, uint8_t *buf, int n);
typedef enum { PHOTO_OK, PHOTO_CUT_SHORT, PHOTO_NOT_PLAIN_JPEG, PHOTO_NO_MEMORY } photo_result_t;

// Fills out with RGB565. Wide pictures fill the screen. Tall ones stand in the middle of a blurred copy.
photo_result_t photo_from_jpeg(photo_read_t read, void *ctx, uint16_t *out);

typedef struct { char id[40]; } photo_id_t;
// The ids in Immich's answer to /api/search/random. Returns how many, or -1 when it isn't such an answer.
int photo_list(const char *json, photo_id_t *out, int max);
// Finds an album by name in Immich's answer to /api/albums. Capitals don't matter.
bool photo_album(const char *json, const char *name, char id[40]);
