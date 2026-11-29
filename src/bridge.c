#include "bridge.h"

#include <stdio.h>
#include <string.h>

#include "eem.h"
#include "host_mac.h"

#define ETH_HDR_LEN 14
#define ARP_PKT_LEN 28 /* htype+ptype+hlen+plen+oper+2*(mac+ip) */
#define MAX_RELAY_FRAME 1600

static const uint8_t HOST_MAC[6] = HOST_MAC_BYTES;

void bridge_init(bridge_ctx *b, usb_eem_dev *dev, utun_dev *utun, uint32_t utun_ip_be)
{
    memset(b, 0, sizeof(*b));
    b->dev = dev;
    b->utun = utun;
    b->utun_ip_be = utun_ip_be;
}

static int send_eth_frame(bridge_ctx *b, const uint8_t *frame, size_t len)
{
    uint8_t eem_packet[EEM_HEADER_SIZE + MAX_RELAY_FRAME + EEM_CRC_LEN + 2];
    size_t eem_len = eem_build_data_packet(frame, len, eem_packet, sizeof(eem_packet));
    if (eem_len == 0) {
        fprintf(stderr, "bridge: eem_build_data_packet failed for %zu-byte frame\n", len);
        return -1;
    }
    eem_len = eem_pad_for_transfer(eem_packet, eem_len, b->dev->max_packet_size);
    return usb_eem_send(b->dev, eem_packet, eem_len);
}

static void send_arp_reply(bridge_ctx *b, const uint8_t *requester_mac, uint32_t requester_ip_be)
{
    uint8_t frame[ETH_HDR_LEN + ARP_PKT_LEN];

    memcpy(frame, requester_mac, 6);
    memcpy(frame + 6, HOST_MAC, 6);
    frame[12] = 0x08;
    frame[13] = 0x06; /* ethertype: ARP */

    uint8_t *arp = frame + ETH_HDR_LEN;
    arp[0] = 0x00; arp[1] = 0x01; /* htype: Ethernet */
    arp[2] = 0x08; arp[3] = 0x00; /* ptype: IPv4 */
    arp[4] = 6;    arp[5] = 4;    /* hlen, plen */
    arp[6] = 0x00; arp[7] = 0x02; /* oper: reply */
    memcpy(arp + 8, HOST_MAC, 6);
    memcpy(arp + 14, &b->utun_ip_be, 4);
    memcpy(arp + 18, requester_mac, 6);
    memcpy(arp + 24, &requester_ip_be, 4);

    send_eth_frame(b, frame, sizeof(frame));
}

void bridge_handle_eem_frame(bridge_ctx *b, const uint8_t *frame, size_t len)
{
    if (len < ETH_HDR_LEN) return;

    /* Point-to-point USB link: there is exactly one peer, so every frame we
     * ever receive is from the device -- always safe to (re)learn its MAC. */
    memcpy(b->device_mac, frame + 6, 6);
    b->device_mac_known = 1;

    uint16_t ethertype = (uint16_t)((frame[12] << 8) | frame[13]);

    if (ethertype == 0x0806 && len >= ETH_HDR_LEN + ARP_PKT_LEN) {
        const uint8_t *arp = frame + ETH_HDR_LEN;
        uint16_t oper = (uint16_t)((arp[6] << 8) | arp[7]);
        uint32_t target_ip_be;
        memcpy(&target_ip_be, arp + 24, 4);

        if (oper == 1 && target_ip_be == b->utun_ip_be) {
            uint32_t sender_ip_be;
            memcpy(&sender_ip_be, arp + 14, 4);
            send_arp_reply(b, arp + 8, sender_ip_be);
        }
        return; /* utun can't carry ARP either way */
    }

    if (ethertype == 0x0800) {
        utun_write(b->utun, frame + ETH_HDR_LEN, len - ETH_HDR_LEN);
    }
}

void bridge_poll_utun(bridge_ctx *b)
{
    uint8_t pkt[MAX_RELAY_FRAME - ETH_HDR_LEN];

    for (;;) {
        ssize_t n = utun_read(b->utun, pkt, sizeof(pkt));
        if (n <= 0) return;

        if (!b->device_mac_known) {
            fprintf(stderr, "bridge: dropping utun packet, device MAC not learned yet\n");
            continue;
        }

        uint8_t frame[ETH_HDR_LEN + sizeof(pkt)];
        memcpy(frame, b->device_mac, 6);
        memcpy(frame + 6, HOST_MAC, 6);
        frame[12] = 0x08;
        frame[13] = 0x00; /* ethertype: IPv4 */
        memcpy(frame + ETH_HDR_LEN, pkt, (size_t)n);

        send_eth_frame(b, frame, ETH_HDR_LEN + (size_t)n);
    }
}
