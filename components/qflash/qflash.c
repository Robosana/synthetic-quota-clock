#include "qflash.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"

#define RX_BUF_SIZE 2048
#define MAX_BLOCK 512
#define SESSION_TIMEOUT_MS 30000

static const qflash_ops_t *s_ops;
static int s_sock = -1;
static TaskHandle_t s_task;
static volatile bool s_running;
static volatile bool s_stop;

static uint8_t s_rx[RX_BUF_SIZE];
static bool s_uploading;
static uint32_t s_last_acked;
static size_t s_total_size;
static size_t s_received;
static TickType_t s_last_tick;
static struct sockaddr_in s_peer;

static void send_raw(const struct sockaddr_in *to, const void *data, size_t len)
{
    if (s_sock >= 0) {
        sendto(s_sock, data, len, 0, (const struct sockaddr *)to, sizeof(*to));
    }
}

static void send_text(const struct sockaddr_in *to, const char *text)
{
    send_raw(to, text, strlen(text));
}

static void send_err(const struct sockaddr_in *to, const char *reason)
{
    char buf[192];
    snprintf(buf, sizeof(buf), "ERR %s\n", reason != NULL && reason[0] ? reason : "failed");
    send_text(to, buf);
}

static void send_ack(const struct sockaddr_in *to, uint32_t block)
{
    uint8_t ack[4] = {
        (uint8_t)(block >> 24), (uint8_t)(block >> 16),
        (uint8_t)(block >> 8), (uint8_t)block,
    };
    send_raw(to, ack, sizeof(ack));
}

static void abort_session(void)
{
    if (s_uploading && s_ops != NULL && s_ops->upload_abort != NULL) {
        s_ops->upload_abort();
    }
    s_uploading = false;
    s_received = 0;
    s_total_size = 0;
    s_last_acked = 0;
}

static void finish_session(const struct sockaddr_in *peer)
{
    bool reboot = false;
    char msg[160] = {0};
    esp_err_t err = s_ops->upload_finish(&reboot, msg, sizeof(msg));
    if (err != ESP_OK) {
        abort_session();
        send_err(peer, msg[0] ? msg : "image rejected");
        return;
    }
    s_uploading = false;
    char reply[192];
    snprintf(reply, sizeof(reply), "DONE %s\n", msg[0] ? msg : "ok");
    send_text(peer, reply);
    if (reboot) {
        vTaskDelay(pdMS_TO_TICKS(700));
        esp_restart();
    }
}

static void handle_data_packet(const struct sockaddr_in *peer, const uint8_t *data, size_t len)
{
    if (len < 5) {
        return;
    }
    uint32_t block = ((uint32_t)data[0] << 24) | ((uint32_t)data[1] << 16) |
                     ((uint32_t)data[2] << 8) | (uint32_t)data[3];
    const uint8_t *payload = data + 4;
    size_t plen = len - 4;

    /* A retransmitted block after a lost ACK: just ACK it again. */
    if (block == s_last_acked && s_last_acked != 0) {
        send_ack(peer, block);
        return;
    }
    if (block != s_last_acked + 1) {
        return;
    }
    if (plen == 0 || plen > MAX_BLOCK || s_received + plen > s_total_size) {
        send_err(peer, "bad block size");
        abort_session();
        return;
    }

    esp_err_t err = s_ops->upload_write(payload, plen);
    if (err != ESP_OK) {
        abort_session();
        send_err(peer, "write failed");
        return;
    }
    s_received += plen;
    s_last_acked = block;
    s_last_tick = xTaskGetTickCount();
    send_ack(peer, block);
    if (s_received == s_total_size) {
        finish_session(peer);
    }
}

static void handle_command(const struct sockaddr_in *peer, const char *cmd)
{
    char status[160] = {0};

    if (strcmp(cmd, "STATUS") == 0 || strcmp(cmd, "PING") == 0) {
        if (s_ops->status != NULL) {
            s_ops->status(status, sizeof(status));
        }
        char reply[192];
        snprintf(reply, sizeof(reply), "STATUS %s\n", status[0] ? status : "ready");
        send_text(peer, reply);
        return;
    }

    if (strncmp(cmd, "BEGIN ", 6) == 0) {
        if (s_uploading) {
            send_err(peer, "busy");
            return;
        }
        char *end = NULL;
        unsigned long size = strtoul(cmd + 6, &end, 10);
        if (end == NULL || end == cmd + 6) {
            send_err(peer, "bad begin");
            return;
        }
        int slot = -1;
        if (*end != '\0') {
            slot = (int)strtol(end, NULL, 10);
        }
        char err[128] = {0};
        esp_err_t e = s_ops->upload_begin((size_t)size, slot, err, sizeof(err));
        if (e != ESP_OK) {
            send_err(peer, err[0] ? err : "begin failed");
            return;
        }
        s_uploading = true;
        s_total_size = (size_t)size;
        s_received = 0;
        s_last_acked = 0;
        s_last_tick = xTaskGetTickCount();
        s_peer = *peer;
        send_text(peer, "READY\n");
        return;
    }

    if (strcmp(cmd, "RECOVER") == 0) {
        if (s_ops->recover == NULL) {
            send_err(peer, "not supported");
            return;
        }
        char msg[160] = {0};
        if (!s_ops->recover(msg, sizeof(msg))) {
            send_err(peer, msg[0] ? msg : "recover failed");
            return;
        }
        char reply[192];
        snprintf(reply, sizeof(reply), "OK %s\n", msg[0] ? msg : "rebooting");
        send_text(peer, reply);
        vTaskDelay(pdMS_TO_TICKS(600));
        esp_restart();
        return;
    }

    if (strncmp(cmd, "BOOT ", 5) == 0) {
        if (s_ops->boot_slot == NULL) {
            send_err(peer, "not supported");
            return;
        }
        int slot = (int)strtol(cmd + 5, NULL, 10);
        char msg[160] = {0};
        if (!s_ops->boot_slot(slot, msg, sizeof(msg))) {
            send_err(peer, msg[0] ? msg : "boot failed");
            return;
        }
        char reply[192];
        snprintf(reply, sizeof(reply), "OK %s\n", msg[0] ? msg : "rebooting");
        send_text(peer, reply);
        vTaskDelay(pdMS_TO_TICKS(600));
        esp_restart();
        return;
    }

    if (strncmp(cmd, "ABORT", 5) == 0) {
        abort_session();
        send_text(peer, "OK aborted\n");
        return;
    }

    send_err(peer, "unknown command");
}

static void qflash_task(void *arg)
{
    (void)arg;
    while (!s_stop) {
        struct sockaddr_in peer;
        socklen_t peer_len = sizeof(peer);
        int n = recvfrom(s_sock, s_rx, sizeof(s_rx), 0, (struct sockaddr *)&peer, &peer_len);
        if (n > 0) {
            if (s_uploading) {
                /* Allow an explicit reset before the block sequence starts. */
                if (n >= 5 && n < 32 && memcmp(s_rx, "ABORT", 5) == 0) {
                    abort_session();
                    send_text(&peer, "OK aborted\n");
                } else {
                    handle_data_packet(&peer, s_rx, (size_t)n);
                }
            } else {
                char cmd[160];
                size_t copy = (size_t)n < sizeof(cmd) - 1 ? (size_t)n : sizeof(cmd) - 1;
                memcpy(cmd, s_rx, copy);
                cmd[copy] = '\0';
                while (copy > 0 && (cmd[copy - 1] == '\n' || cmd[copy - 1] == '\r' ||
                                    cmd[copy - 1] == ' ')) {
                    cmd[--copy] = '\0';
                }
                if (copy > 0) {
                    handle_command(&peer, cmd);
                }
            }
        } else if (s_uploading) {
            TickType_t elapsed = xTaskGetTickCount() - s_last_tick;
            if (elapsed >= pdMS_TO_TICKS(SESSION_TIMEOUT_MS)) {
                abort_session();
                send_err(&s_peer, "upload timeout");
            }
        }
    }
    if (s_uploading) {
        abort_session();
    }
    s_running = false;
    vTaskDelete(NULL);
}

esp_err_t qflash_start(const qflash_ops_t *ops)
{
    if (ops == NULL || s_running) {
        return ESP_ERR_INVALID_STATE;
    }
    s_ops = ops;
    s_stop = false;
    s_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
    if (s_sock < 0) {
        s_ops = NULL;
        return ESP_FAIL;
    }
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(QFLASH_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(s_sock, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(s_sock);
        s_sock = -1;
        s_ops = NULL;
        return ESP_FAIL;
    }
    struct timeval tv = {.tv_sec = 1, .tv_usec = 0};
    setsockopt(s_sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    s_uploading = false;
    s_running = true;
    if (xTaskCreate(qflash_task, "qflash", 8192, NULL, 4, &s_task) != pdPASS) {
        s_running = false;
        close(s_sock);
        s_sock = -1;
        s_ops = NULL;
        return ESP_FAIL;
    }
    return ESP_OK;
}

void qflash_stop(void)
{
    if (!s_running) {
        return;
    }
    s_stop = true;
    for (int i = 0; i < 50 && s_running; i++) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (s_sock >= 0) {
        close(s_sock);
        s_sock = -1;
    }
    s_task = NULL;
    s_ops = NULL;
    s_uploading = false;
}
