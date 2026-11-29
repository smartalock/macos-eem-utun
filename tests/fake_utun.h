#ifndef FAKE_UTUN_H
#define FAKE_UTUN_H

#include <stddef.h>
#include <stdint.h>

extern uint8_t g_utun_last_write[2048];
extern size_t g_utun_last_write_len;

/* Makes the next utun_read() call return this packet once, then 0. */
void fake_utun_queue_read(const uint8_t *data, size_t len);

#endif
