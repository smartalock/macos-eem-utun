/* Stand-in for src/utun.c's utun_read/utun_write, used only by the offline
 * bridge test. Must not be linked alongside src/utun.c (duplicate symbol). */
#include "fake_utun.h"

#include <string.h>

#include "../src/utun.h"

uint8_t g_utun_last_write[2048];
size_t g_utun_last_write_len;

static uint8_t g_queued[2048];
static size_t g_queued_len;

void fake_utun_queue_read(const uint8_t *data, size_t len)
{
    memcpy(g_queued, data, len);
    g_queued_len = len;
}

ssize_t utun_read(utun_dev *ut, uint8_t *buf, size_t cap)
{
    (void)ut;
    if (g_queued_len == 0) return 0;
    size_t n = g_queued_len > cap ? cap : g_queued_len;
    memcpy(buf, g_queued, n);
    g_queued_len = 0; /* one-shot */
    return (ssize_t)n;
}

ssize_t utun_write(utun_dev *ut, const uint8_t *buf, size_t len)
{
    (void)ut;
    if (len <= sizeof(g_utun_last_write)) {
        memcpy(g_utun_last_write, buf, len);
        g_utun_last_write_len = len;
    }
    return (ssize_t)len;
}
