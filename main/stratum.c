/* Stratum v1 client: keeps a pool connection, tracks the current job, submits shares. */
#include <stdio.h>
#include <string.h>
#include "esp_app_desc.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "app.h"
#include "config.h"
#include "stratum_msg.h"

static const char *TAG = "stratum";

#define LINE_BUF 8192
#define IDLE_TIMEOUT_S 180
/* With nothing heard for this long, the connection is probed, and given up after a few unanswered probes. */
#define KEEPALIVE_IDLE_S 60
#define KEEPALIVE_INTERVAL_S 10
#define KEEPALIVE_PROBES 3

static int sock = -1;
static SemaphoreHandle_t tx_lock, job_lock;
static job_t job;
static bool have_job;
static volatile uint32_t generation;
static uint32_t en2_counter, submit_id;
/* Bumped for each pool connection: a share found on work from an earlier one is not sent. */
static uint32_t session_id;
/* The last mining.set_difficulty, for the next job; 0 until the pool sends one. */
static double next_diff;
static char extranonce1[EXTRANONCE1_MAX];
static size_t en2_size;
static char line[LINE_BUF];
/* The name the pool knows this miner by: the payout address, then the worker name if there is one. */
static char user[sizeof(g_settings.btc_address) + sizeof(g_settings.worker)];

static bool send_line(const char *msg)
{
    bool ok = false;
    xSemaphoreTake(tx_lock, portMAX_DELAY);
    if (sock >= 0) ok = send(sock, msg, strlen(msg), 0) == (ssize_t)strlen(msg);
    xSemaphoreGive(tx_lock);
    return ok;
}

uint32_t stratum_generation(void)
{
    return generation;
}

bool stratum_get_work(uint32_t *gen, work_t *work)
{
    bool ok;
    xSemaphoreTake(job_lock, portMAX_DELAY);
    /* without a difficulty, every hash would count as a share */
    ok = have_job && job.difficulty > 0;
    if (ok) {
        *gen = generation;
        work_build(&job, en2_counter++, work);
        work->session = session_id;
    }
    xSemaphoreGive(job_lock);
    return ok;
}

static void show_difficulty(double d)
{
    state_lock();
    g_state.pool_diff = d;
    state_unlock();
}

void stratum_submit(const work_t *work, uint32_t nonce)
{
    char msg[384];
    xSemaphoreTake(job_lock, portMAX_DELAY);
    bool current = work->session == session_id;
    uint32_t id = STRATUM_ID_SUBMIT_BASE + submit_id++;
    xSemaphoreGive(job_lock);
    if (!current) {
        ESP_LOGW(TAG, "share not sent, it is from an earlier pool connection");
        return;
    }
    snprintf(msg, sizeof(msg),
             "{\"id\":%u,\"method\":\"mining.submit\",\"params\":[\"%s\",\"%s\",\"%s\",\"%s\",\"%08x\"]}\n",
             (unsigned)id, user, work->job_id, work->en2_hex, work->ntime_hex, (unsigned)nonce);
    if (!send_line(msg)) ESP_LOGW(TAG, "share not sent, pool offline");
}

/* Built into from each mining.notify, then copied in under the lock. */
static job_t incoming;

static void on_message(const char *text)
{
    stratum_msg_t m;

    switch (stratum_parse(text, extranonce1, en2_size, &m, &incoming)) {
    case STRATUM_BAD_JSON:
        ESP_LOGW(TAG, "bad json from pool");
        break;
    case STRATUM_NOTIFY:
        incoming.difficulty = next_diff; /* a set_difficulty applies from the next job on */
        xSemaphoreTake(job_lock, portMAX_DELAY);
        have_job = m.ok;
        if (m.ok) job = incoming;
        generation++;
        xSemaphoreGive(job_lock);
        if (m.ok) show_difficulty(next_diff);
        else ESP_LOGE(TAG, "could not use job %s", m.job_id);
        break;
    case STRATUM_DIFFICULTY: {
        next_diff = m.difficulty;
        ESP_LOGI(TAG, "difficulty %g", next_diff);
        /* A job that came before any difficulty is not mined; give it this one. */
        xSemaphoreTake(job_lock, portMAX_DELAY);
        bool waiting = have_job && job.difficulty <= 0;
        if (waiting) {
            job.difficulty = next_diff;
            generation++;
        }
        xSemaphoreGive(job_lock);
        if (waiting) show_difficulty(next_diff);
        break;
    }
    case STRATUM_SUBSCRIBED:
        if (m.ok) {
            strcpy(extranonce1, m.extranonce1);
            en2_size = m.en2_size;
        } else {
            ESP_LOGE(TAG, "subscribe failed");
        }
        break;
    case STRATUM_AUTHORIZED:
        if (!m.ok) ESP_LOGE(TAG, "pool rejected the worker name");
        break;
    case STRATUM_SUBMITTED:
        state_lock();
        if (m.ok) g_state.shares_ok++;
        else g_state.shares_bad++;
        state_unlock();
        if (!m.ok) ESP_LOGW(TAG, "share rejected: %s", text);
        break;
    case STRATUM_IGNORED:
        break;
    }
}

static int pool_connect(void)
{
    struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM}, *res;
    char port[8];
    snprintf(port, sizeof(port), "%u", g_settings.pool_port);
    if (getaddrinfo(g_settings.pool_host, port, &hints, &res) != 0 || !res) return -1;

    int s = socket(res->ai_family, res->ai_socktype, 0);
    if (s >= 0 && connect(s, res->ai_addr, res->ai_addrlen) != 0) {
        close(s);
        s = -1;
    }
    freeaddrinfo(res);
    if (s >= 0) {
        /* a pool gone quiet, or a route to it that died with no word, ends the session */
        struct timeval tv = {.tv_sec = IDLE_TIMEOUT_S};
        int on = 1, idle = KEEPALIVE_IDLE_S, interval = KEEPALIVE_INTERVAL_S, probes = KEEPALIVE_PROBES;
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof(on));
        setsockopt(s, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle));
        setsockopt(s, IPPROTO_TCP, TCP_KEEPINTVL, &interval, sizeof(interval));
        setsockopt(s, IPPROTO_TCP, TCP_KEEPCNT, &probes, sizeof(probes));
    }
    return s;
}

static void set_connected(bool up)
{
    state_lock();
    g_state.pool_connected = up;
    state_unlock();
}

/* Runs one pool session; returns when the connection is lost. */
static void session(void)
{
    char hello[512];
    size_t used = 0;

    extranonce1[0] = 0;
    next_diff = 0; /* this pool's difficulty is not known yet */
    show_difficulty(0);
    snprintf(hello, sizeof(hello),
             "{\"id\":%d,\"method\":\"mining.subscribe\",\"params\":[\"cyd-miner/%s\"]}\n"
             "{\"id\":%d,\"method\":\"mining.suggest_difficulty\",\"params\":[%g]}\n"
             "{\"id\":%d,\"method\":\"mining.authorize\",\"params\":[\"%s\",\"x\"]}\n",
             STRATUM_ID_SUBSCRIBE, esp_app_get_description()->version, STRATUM_ID_SUGGEST, (double)SUGGEST_DIFFICULTY,
             STRATUM_ID_AUTHORIZE, user);
    if (!send_line(hello)) return;
    set_connected(true);
    ESP_LOGI(TAG, "connected to %s:%u", g_settings.pool_host, g_settings.pool_port);

    for (;;) {
        if (used == LINE_BUF - 1) {
            ESP_LOGE(TAG, "line too long");
            return;
        }
        int n = recv(sock, line + used, LINE_BUF - 1 - used, 0);
        if (n <= 0) return; /* closed, error, or nothing heard for IDLE_TIMEOUT_S */
        used += n;
        line[used] = 0;

        char *start = line, *nl;
        while ((nl = strchr(start, '\n'))) {
            *nl = 0;
            if (nl > start) on_message(start);
            start = nl + 1;
        }
        used -= start - line;
        memmove(line, start, used);
    }
}

static void stratum_task(void *arg)
{
    for (;;) {
        state_lock();
        bool wifi = g_state.wifi_connected;
        state_unlock();

        int s = wifi ? pool_connect() : -1;
        if (s >= 0) {
            xSemaphoreTake(job_lock, portMAX_DELAY);
            session_id++;
            xSemaphoreGive(job_lock);
            xSemaphoreTake(tx_lock, portMAX_DELAY);
            sock = s;
            xSemaphoreGive(tx_lock);

            session();

            xSemaphoreTake(tx_lock, portMAX_DELAY);
            sock = -1;
            xSemaphoreGive(tx_lock);
            close(s);

            xSemaphoreTake(job_lock, portMAX_DELAY);
            have_job = false;
            generation++;
            xSemaphoreGive(job_lock);
            set_connected(false);
            ESP_LOGW(TAG, "pool connection lost");
        }
        vTaskDelay(pdMS_TO_TICKS(5000));
    }
}

void stratum_wifi_lost(void)
{
    if (!tx_lock) return; /* not mining: setup mode */
    /* recv() would otherwise wait out IDLE_TIMEOUT_S on a connection that is gone */
    xSemaphoreTake(tx_lock, portMAX_DELAY);
    if (sock >= 0) shutdown(sock, SHUT_RDWR);
    xSemaphoreGive(tx_lock);
}

void stratum_start(void)
{
    strcpy(user, g_settings.btc_address);
    if (g_settings.worker[0]) {
        strcat(user, ".");
        strcat(user, g_settings.worker);
    }
    tx_lock = xSemaphoreCreateMutex();
    job_lock = xSemaphoreCreateMutex();
    xTaskCreatePinnedToCore(stratum_task, "stratum", 6144, NULL, 5, NULL, 0);
}
