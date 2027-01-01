#include "reach.h"
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "lwip/ip_addr.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "ping/ping_sock.h"

#define LEARN_US (30 * 60 * 1000000LL)

static const char *TAG = "reach";
static char s_host[112];
static int s_port;
static ip_addr_t s_addr;
static bool s_named, s_have_addr, s_router_pings;
static volatile bool s_by_address;
static int64_t s_learn_at;

void reach_init(const char *server)
{
    bool tls = !strncmp(server, "https://", 8);
    snprintf(s_host, sizeof s_host, "%s", strstr(server, "://") ? strstr(server, "://") + 3 : server);
    s_host[strcspn(s_host, "/")] = 0;
    char *colon = strrchr(s_host, ':');
    s_port = colon ? atoi(colon + 1) : tls ? 443 : 80;
    if (colon) *colon = 0;
    ip_addr_t a;
    s_named = !ipaddr_aton(s_host, &a);
}

// lwIP asks this before it looks up any name (CONFIG_LWIP_HOOK_NETCONN_EXT_RESOLVE_CUSTOM).
int lwip_hook_netconn_external_resolve(const char *name, ip_addr_t *addr, u8_t type, err_t *err)
{
    if (!s_by_address || strcmp(name, s_host)) return 0;
    *addr = s_addr;
    *err = ERR_OK;
    return 1;
}

static bool look_up(ip_addr_t *out)
{
    struct addrinfo *r = NULL;
    const struct addrinfo want = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM};
    bool ok = !getaddrinfo(s_host, NULL, &want, &r) && r;
    if (ok) ip_addr_set_ip4_u32(out, ((struct sockaddr_in *)r->ai_addr)->sin_addr.s_addr);
    if (r) freeaddrinfo(r);
    return ok;
}

static void ping_end(esp_ping_handle_t h, void *done) { xSemaphoreGive(done); }

static bool router_answers(void)
{
    esp_netif_ip_info_t ip;
    esp_netif_t *n = esp_netif_get_default_netif();
    if (!n || esp_netif_get_ip_info(n, &ip) != ESP_OK || !ip.gw.addr) return false;
    esp_ping_config_t c = ESP_PING_DEFAULT_CONFIG();
    c.count = 3, c.interval_ms = 300, c.timeout_ms = 700;
    ip_addr_set_ip4_u32(&c.target_addr, ip.gw.addr);
    SemaphoreHandle_t done = xSemaphoreCreateBinary();
    const esp_ping_callbacks_t cb = {.cb_args = done, .on_ping_end = ping_end};
    esp_ping_handle_t h = NULL;
    uint32_t got = 0;
    if (done && esp_ping_new_session(&c, &cb, &h) == ESP_OK) {
        esp_ping_start(h);
        xSemaphoreTake(done, portMAX_DELAY);
        esp_ping_get_profile(h, ESP_PING_PROF_REPLY, &got, sizeof got);
        esp_ping_delete_session(h);
    }
    if (done) vSemaphoreDelete(done);
    return got > 0;
}

void reach_worked(void)
{
    int64_t now = esp_timer_get_time();
    if (s_learn_at && now < s_learn_at) return;
    s_learn_at = now + LEARN_US;
    s_by_address = false;
    ip_addr_t a;
    if (s_named) {
        if (look_up(&a)) s_addr = a, s_have_addr = true;
        else s_by_address = s_have_addr;
    }
    s_router_pings = router_answers() || s_router_pings;
    ESP_LOGI(TAG, "Name %s, router %s", !s_named ? "not used" : s_by_address ? "not found" : "found", s_router_pings ? "answers pings" : "doesn't answer pings");
}

// 0 when connected, or why not
static int knock(const ip_addr_t *to)
{
    int s = socket(AF_INET, SOCK_STREAM, 0), e = ETIMEDOUT;
    if (s < 0) return errno;
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(s_port)};
    a.sin_addr.s_addr = ip_2_ip4(to)->addr;
    fcntl(s, F_SETFL, O_NONBLOCK);
    if (!connect(s, (struct sockaddr *)&a, sizeof a)) e = 0;
    else if (errno != EINPROGRESS) e = errno;
    else {
        fd_set w;
        FD_ZERO(&w);
        FD_SET(s, &w);
        struct timeval t = {.tv_sec = 3};
        socklen_t n = sizeof e;
        if (select(s + 1, NULL, &w, NULL, &t) > 0) getsockopt(s, SOL_SOCKET, SO_ERROR, &e, &n);
    }
    close(s);
    return e;
}

reach_t reach_check(void)
{
    ip_addr_t a;
    bool found = true;
    if (!s_named) ipaddr_aton(s_host, &a);
    else if (s_by_address) a = s_addr;
    else found = look_up(&a);
    int e = found ? knock(&a) : 0;
    ESP_LOGW(TAG, "Name %s, connection %d", found ? "fine" : "not found", e);
    if (found && !e) return REACH_SILENT;
    if (found && (e == ECONNREFUSED || e == ECONNRESET)) return REACH_REFUSED;
    if (s_router_pings && !router_answers()) return REACH_NO_NETWORK;
    if (found) {
        s_by_address = false;  // in case the server has moved to another address
        return REACH_NO_SERVER;
    }
    s_by_address = s_have_addr;
    s_learn_at = esp_timer_get_time() + LEARN_US;
    return s_have_addr ? REACH_BY_ADDRESS : REACH_NO_NAME;
}
