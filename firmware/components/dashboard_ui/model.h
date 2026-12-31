// Everything the screens show, as plain C data. Filled by unraid.c.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define BIG EXT_RAM_BSS_ATTR  // keep large things out of the chip's small fast memory
#else
#define BIG
#endif

#define MAX_DRIVES 32
#define MAX_CONTAINERS 96
#define MAX_ISSUES 8
#define MAX_NOTES 12

typedef enum { LVL_OK, LVL_WARN, LVL_BAD } level_t;
typedef enum { KIND_PARITY, KIND_DATA, KIND_POOL } kind_t;

typedef struct {
    char name[20], label[8], model[32], state[20];
    uint8_t kind, level;
    bool asleep;
    int16_t temp, used_pct;  // -1 when unknown
    float size_tb, free_tb;  // free_tb is -1 for parity
} drive_t;

typedef struct { char name[40], id[72], state[20], icon[200]; uint8_t level; bool running; } container_t;
typedef struct { char text[74]; uint8_t level; bool container; } issue_t;
typedef struct { char text[94], detail[104]; uint8_t level; int64_t at; } note_t;

typedef struct {
    int64_t now;       // UTC seconds, from the server
    char host[24], version[16], array_state[16];
    int64_t booted_at;
    uint32_t uptime;
    uint8_t level;
    int n_issues, total_issues;
    issue_t issues[MAX_ISSUES];
    float array_tb, array_free_tb;
    bool check_active, check_paused;
    char check_name[20];
    float check_pct;
    int32_t check_eta;
    int64_t last_check_at;
    bool last_check_ok;
    int last_check_errors;
    int n_drives;
    drive_t drives[MAX_DRIVES];
    int cpu_pct, cpu_temp, cpu_threads, ram_pct;
    float ram_used, ram_total;
    bool have_net;
    float net_rx, net_tx;  // Mb/s
    bool have_containers;
    int containers_running, containers_total, n_containers;
    container_t containers[MAX_CONTAINERS];
    bool have_ups, ups_on_battery;
    int ups_charge;
    int notes_alert, notes_warn, notes_info, n_notes;
    note_t notes[MAX_NOTES];
} model_t;

typedef enum { ACT_START, ACT_STOP, ACT_RESTART } act_t;

// What one container is using right now
typedef struct { char id[72]; float cpu, gb; uint32_t at; } usage_t;  // cpu: percent of one thread
typedef enum { USAGE_WAITING, USAGE_OK, USAGE_TOO_OLD, USAGE_FAILED } usage_state_t;
