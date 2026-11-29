#include "net_dump.h"

#include <arpa/inet.h>
#include <stdio.h>
#include <string.h>

static void print_mac(const uint8_t *mac)
{
    printf("%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

static const char *dhcp_msg_type_name(uint8_t t)
{
    switch (t) {
    case 1: return "DISCOVER";
    case 2: return "OFFER";
    case 3: return "REQUEST";
    case 4: return "DECLINE";
    case 5: return "ACK";
    case 6: return "NAK";
    case 7: return "RELEASE";
    case 8: return "INFORM";
    default: return "?";
    }
}

void net_dump_frame(const uint8_t *frame, size_t len)
{
    if (len < 14) {
        printf("frame: %zu bytes (too short for an Ethernet header)\n", len);
        return;
    }

    const uint8_t *dst = frame;
    const uint8_t *src = frame + 6;
    uint16_t ethertype = (uint16_t)((frame[12] << 8) | frame[13]);

    printf("frame: ");
    print_mac(dst);
    printf(" <- ");
    print_mac(src);
    printf(" ethertype=0x%04x len=%zu\n", ethertype, len);

    if (ethertype != 0x0800 || len < 14 + 20) return; /* only IPv4 decoded further */

    const uint8_t *ip = frame + 14;
    uint8_t ihl = (uint8_t)((ip[0] & 0x0F) * 4);
    uint8_t proto = ip[9];

    struct in_addr src_addr, dst_addr;
    memcpy(&src_addr, ip + 12, 4);
    memcpy(&dst_addr, ip + 16, 4);
    printf("  ip: %s -> ", inet_ntoa(src_addr));
    printf("%s proto=%u\n", inet_ntoa(dst_addr), proto);

    if (proto != 17 || len < 14 + (size_t)ihl + 8) return; /* UDP only */

    const uint8_t *udp = ip + ihl;
    uint16_t sport = (uint16_t)((udp[0] << 8) | udp[1]);
    uint16_t dport = (uint16_t)((udp[2] << 8) | udp[3]);
    printf("  udp: sport=%u dport=%u\n", sport, dport);

    if (!((sport == 67 && dport == 68) || (sport == 68 && dport == 67))) return;

    const uint8_t *bootp = udp + 8;
    size_t bootp_len = len - (size_t)(bootp - frame);
    if (bootp_len < 240 || memcmp(bootp + 236, "\x63\x82\x53\x63", 4) != 0) {
        printf("  bootp: payload present but no valid DHCP magic cookie\n");
        return;
    }

    struct in_addr yiaddr;
    memcpy(&yiaddr, bootp + 16, 4);

    const uint8_t *opt = bootp + 240;
    const uint8_t *opt_end = frame + len;
    uint8_t msg_type = 0;
    while (opt < opt_end && *opt != 0xFF) {
        uint8_t code = *opt++;
        if (code == 0) continue; /* pad */
        if (opt >= opt_end) break;
        uint8_t olen = *opt++;
        if (opt + olen > opt_end) break;
        if (code == 53 && olen == 1) msg_type = opt[0];
        opt += olen;
    }

    printf("  bootp: %s", dhcp_msg_type_name(msg_type));
    if (msg_type == 2) printf(" *** DHCPOFFER received: yiaddr=%s ***", inet_ntoa(yiaddr));
    printf("\n");
}
