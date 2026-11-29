#ifndef NET_DUMP_H
#define NET_DUMP_H

#include <stddef.h>
#include <stdint.h>

/* Logs a one-line summary of an Ethernet frame, decoding IPv4/UDP/BOOTP far
 * enough to flag a DHCPOFFER. Used only while DHCP is in progress. */
void net_dump_frame(const uint8_t *frame, size_t len);

#endif
