#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

/* Simple reliable UDP firmware/recovery protocol (see tools/qflash.py).
 *
 * Commands (text datagrams to UDP 6969):
 *   STATUS                  -> "STATUS <status>\n"
 *   BEGIN <size> <slot>     -> "READY\n" or "ERR <reason>\n" (slot: -1 auto, 0, 1)
 *   RECOVER                 -> "OK <reason>\n" or "ERR <reason>\n"
 *   BOOT <slot>             -> "OK <reason>\n" or "ERR <reason>\n"
 *
 * Upload data packets are: 4-byte big-endian block number (1-based) followed
 * by up to 512 payload bytes. The device replies with a 4-byte big-endian ACK
 * for each block (duplicates are re-ACKed) and after the last block sends
 * "DONE <reason>\n" (or "ERR <reason>\n").
 */
#define QFLASH_PORT 6969

typedef struct {
    /* Fill out with human-readable mode/status text. Must not contain a newline. */
    void (*status)(char *out, size_t out_len);
    /* Erase otadata (select factory recovery) and return true if the caller
     * should reboot after sending the reply. */
    bool (*recover)(char *out, size_t out_len);
    /* Select OTA slot (0 or 1) and return true if the caller should reboot. */
    bool (*boot_slot)(int slot, char *out, size_t out_len);
    esp_err_t (*upload_begin)(size_t size, int slot, char *err, size_t err_len);
    esp_err_t (*upload_write)(const uint8_t *data, size_t len);
    esp_err_t (*upload_finish)(bool *reboot, char *msg, size_t msg_len);
    void (*upload_abort)(void);
} qflash_ops_t;

esp_err_t qflash_start(const qflash_ops_t *ops);
void qflash_stop(void);
