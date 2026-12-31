// Reads Unraid's own API (GraphQL at /graphql) into a model_t. The one thing it can change is whether a
// container runs, through unraid_control(), and only when the key allows it.
// Plain C with no board code, so the same file is tested on a PC against Unraid's published schemas.
#pragma once
#include "model.h"

// Sends one GraphQL request body and returns the HTTP status, or a negative number when nothing answered.
// *reply is owned by the caller of this function type and stays valid until the next call.
// *date is the reply's Date header in UTC seconds, or 0.
typedef int (*unraid_post_t)(void *ctx, const char *body, const char **reply, int64_t *date);

typedef enum {
    UNRAID_OK,
    UNRAID_NO_REPLY,     // nothing answered at that address
    UNRAID_NOT_API,      // something answered, but not Unraid's API
    UNRAID_HTTPS,        // the server insists on https
    UNRAID_KEY_REFUSED,  // wrong or deleted API key
    UNRAID_DENIED,       // the key lacks a permission: see unraid_detail()
} unraid_result_t;

typedef struct unraid unraid_t;

// ignore: names of drives and containers never to flag, separated by commas.
unraid_t *unraid_new(unraid_post_t post, void *ctx, const char *ignore);
// Asks whatever is due and refreshes the model. Call every few seconds with a millisecond clock.
unraid_result_t unraid_poll(unraid_t *u, uint32_t now_ms);
// Starts, stops or restarts a container, and waits until Unraid says it is done, which can take half a minute.
unraid_result_t unraid_control(unraid_t *u, const char *id, act_t act);
const model_t *unraid_model(const unraid_t *u);
const char *unraid_detail(const unraid_t *u);
// True once after the set of containers, and so perhaps their icon addresses, has changed.
bool unraid_icons_due(unraid_t *u);

// ---------- what each container is using ----------
// Unraid only streams this, over a WebSocket in the graphql-transport-ws form.
#define USAGE_QUERY "subscription{dockerContainerStats{id cpuPercent memUsage}}"
typedef enum { FEED_OTHER, FEED_READY, FEED_PING, FEED_USAGE, FEED_TOO_OLD, FEED_REFUSED } feed_t;
// Reads one message from the stream. Fills *out for FEED_USAGE, all but .at.
feed_t unraid_feed(const char *message, usage_t *out);
