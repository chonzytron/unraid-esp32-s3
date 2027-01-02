// Checks the Joplin parsers. usage: test_todos
#include <stdio.h>
#include <string.h>
#include "todos.h"

static int fail(const char *why)
{
    fprintf(stderr, "%s\n", why);
    return 1;
}

int main(void)
{
    todo_t list[4], one;
    bool more = true;
    char names[4][40], cursor[80], session[80], done[800];
    const char *search =
        "{\"items\":["
        "{\"id\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\",\"title\":\"Buy milk\",\"is_todo\":1,\"todo_completed\":0,\"todo_due\":100},"
        "{\"id\":\"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\",\"title\":\"Done already\",\"is_todo\":1,\"todo_completed\":9,\"todo_due\":0},"
        "{\"id\":\"cccccccccccccccccccccccccccccccc\",\"title\":\"A note\",\"is_todo\":0,\"todo_completed\":0}"
        "],\"has_more\":false}";
    const char *note =
        "Pay the bill\n\nThe electricity one\n\n"
        "id: dddddddddddddddddddddddddddddddd\n"
        "parent_id: 000000000000000000000000000000F1\n"
        "created_time: 2020-10-15T10:34:16.044Z\n"
        "updated_time: 2021-01-28T23:10:30.054Z\n"
        "is_todo: 1\n"
        "todo_due: 1602760405000\n"
        "todo_completed: 0\n"
        "deleted_time: 0\n"
        "type_: 1";
    const char *kids =
        "{\"items\":[{\"id\":\"1\",\"name\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa.md\"},"
        "{\"id\":\"2\",\"name\":\"locks\"}],\"has_more\":true,\"cursor\":\"abc+/=\"}";

    if (todos_from_search(search, list, 4, &more) != 1 || more || strcmp(list[0].title, "Buy milk") || list[0].due != 100)
        return fail("search");
    if (!todo_from_note(note, &one) || strcmp(one.title, "Pay the bill") || one.due != 1602760405000LL) return fail("note");
    if (todo_encrypted(note) || !todo_encrypted("JED0102xxxx") || !todo_encrypted("encryption_applied: 1")) return fail("encrypted");
    if (!todo_complete_note(note, 1700000000123LL, done, sizeof done) || !strstr(done, "todo_completed: 1700000000123") ||
        !strstr(done, "updated_time: 2023-11-14T22:13:20.123Z"))
        return fail("complete");
    if (todo_note_names(kids, names, 4, cursor, sizeof cursor, &more) != 1 || !more || strcmp(names[0], "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa.md") ||
        strcmp(cursor, "abc+/="))
        return fail("children");
    if (!todo_session("{\"id\":\"sess-1\",\"user_id\":\"u\"}", session) || strcmp(session, "sess-1")) return fail("session");
    list[0] = (todo_t){.title = "later", .due = 50};
    list[1] = (todo_t){.title = "none", .due = 0};
    list[2] = (todo_t){.title = "soon", .due = 10};
    todos_sort(list, 3);
    if (strcmp(list[0].title, "soon") || strcmp(list[1].title, "later") || strcmp(list[2].title, "none")) return fail("sort");
    puts("ok");
    return 0;
}
