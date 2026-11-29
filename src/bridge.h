#ifndef BRIDGE_H
#define BRIDGE_H

#include <stddef.h>
#include <stdint.h>

#include "usb_eem.h"
#include "utun.h"

typedef struct {
    usb_eem_dev *dev;
    utun_dev *utun;
    uint32_t utun_ip_be; /* our address on the device's subnet, from DHCP */
    uint8_t device_mac[6];
    int device_mac_known;
} bridge_ctx;

void bridge_init(bridge_ctx *b, usb_eem_dev *dev, utun_dev *utun, uint32_t utun_ip_be);

/* Called for every Ethernet frame arriving over EEM once the bridge is
 * active. This is a strict point-to-point link with exactly one peer, so
 * the relay is unconditional: any IPv4 packet is written straight to utun
 * regardless of its destination address -- there's nothing else on this
 * link it could be for. ARP is the one exception: utun can't carry ARP at
 * all, so we answer on our own behalf and otherwise ignore it. Also
 * (re)learns the device's MAC from the frame's source address as a side
 * effect, since every frame we ever receive is from that one peer. */
void bridge_handle_eem_frame(bridge_ctx *b, const uint8_t *frame, size_t len);

/* Drains whatever is waiting on the utun fd right now and relays each
 * packet to the device over EEM, framed with the learned device MAC. */
void bridge_poll_utun(bridge_ctx *b);

#endif
