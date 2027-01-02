// Joplin to-dos, as plain C with no board code, so the parsers can be tested on a PC.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define MAX_TODOS 24

typedef struct {
    char id[40];
    char title[80];
    int64_t due;  // UTC milliseconds, 0 when none
} todo_t;

// Data API search answer. Returns how many, or -1 when it isn't such an answer.
int todos_from_search(const char *json, todo_t *out, int max, bool *more);
// One serialized Joplin note. True when it is an unfinished to-do that isn't in the trash.
bool todo_from_note(const char *text, todo_t *out);
bool todo_encrypted(const char *text);
// Rewrites a serialized note so the to-do is done. now_ms is UTC milliseconds.
bool todo_complete_note(const char *text, int64_t now_ms, char *out, int cap);
// Note file names in a Joplin Server children listing, such as "abcd....md". Returns how many, or -1.
int todo_note_names(const char *json, char names[][40], int max, char *cursor, int cursor_cap, bool *more);
bool todo_session(const char *json, char id[80]);  // Joplin Server login
void todos_sort(todo_t *list, int n);              // overdue and due soon first, then the rest
