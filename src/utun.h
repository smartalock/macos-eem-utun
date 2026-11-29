#ifndef UTUN_H
#define UTUN_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

typedef struct {
    int fd;
    char name[16]; /* e.g. "utun7", filled in by the kernel */
} utun_dev;

/* Creates a new utun device; the kernel picks the next free unit number.
 * Requires root on current macOS (confirmed empirically, both in testing and
 * in real use -- contradicts older docs claiming unprivileged utun creation
 * works). Returns 0 on success, -1 with a message suggesting sudo on EPERM. */
int utun_open(utun_dev *ut);

/* Assigns a point-to-point IPv4 address: local_be becomes the utun
 * interface's own address, peer_be the address routed through it (BSD
 * installs a route to this explicit destination for POINTOPOINT interfaces
 * regardless of mask_be -- confirmed empirically on real hardware, so
 * mask_be doesn't meaningfully change routing scope here, just cosmetics).
 * All three in network byte order. Requires root (SIOCAIFADDR). Returns 0
 * on success, -1 with a message suggesting sudo on EPERM/EACCES. */
int utun_set_addr(utun_dev *ut, uint32_t local_be, uint32_t peer_be, uint32_t mask_be);

/* Non-blocking read of one raw IPv4 packet (the kernel's 4-byte address-family
 * prefix is stripped, and non-IPv4 packets -- e.g. the automatic IPv6
 * link-local traffic every utun gets -- are silently dropped). Returns bytes
 * read, 0 if nothing available right now, -1 on error. */
ssize_t utun_read(utun_dev *ut, uint8_t *buf, size_t cap);

/* Writes one raw IPv4 packet (the 4-byte prefix is added internally). */
ssize_t utun_write(utun_dev *ut, const uint8_t *buf, size_t len);

void utun_close(utun_dev *ut);

#endif
