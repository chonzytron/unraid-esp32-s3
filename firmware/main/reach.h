// Finds out why Unraid can't be reached, and gets round the two causes the board can fix itself: a router that stops
// answering for the server's name, and a Wi-Fi link that looks fine but carries nothing.
#pragma once

typedef enum {
    REACH_BY_ADDRESS,  // the name lookup failed, so the last address that worked is used from now on: try again
    REACH_NO_NAME,
    REACH_REFUSED,
    REACH_SILENT,      // the server accepts connections, so its API is what is quiet
    REACH_NO_SERVER,
    REACH_NO_NETWORK,  // the router doesn't answer either, though it did before
} reach_t;

void reach_init(const char *server);  // as on the setup page
void reach_worked(void);              // after an answer: now and then remembers the server's address
reach_t reach_check(void);            // after a failure. Can take some seconds
